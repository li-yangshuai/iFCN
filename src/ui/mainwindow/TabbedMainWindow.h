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
class MolecularEditor;
class Array32Editor;
class MolecularPage;
class QTabBar;
class QWidget;

class TabbedMainWindow : public QMainWindow
{
public:
    enum class InitialPage { Home, FCN };
    explicit TabbedMainWindow(InitialPage page = InitialPage::Home, QWidget *parent = nullptr);
    ~TabbedMainWindow() override;

    void openHome();
    void openNewTab();
    void openManualTab();
    MolecularEditor *openMolecularTab(const QString &fileName = {});
    Array32Editor *openArray32Tab(const QString &fileName = {});
    void updateTabTitle(MainWindow *editor, const QString &fileName);
    MainWindow *openFileInNewTab(const QString &fileName, bool forceGateLevelMapping = false);
    MainWindow *openVerilogSourceInNewTab(const QString &sourceText,
                                          const QString &sourcePath);

private:
    void addHomeAction(QMainWindow *editor);
    bool addMolecularPage(MolecularPage *editor, const QString &path);
    void updateWindowFont();
    void alignDocumentTabs();
    QMainWindow *editorAt(int index) const;
    int tabIndex(QMainWindow *editor) const;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool shouldCenterPopupWidget(QWidget *popup) const;
    void scheduleCenterPopupWidget(QWidget *popup) const;
    void centerPopupWidget(QWidget *popup) const;
    MainWindow *createEditor();
    MainWindow *addEditorTab(const QString &title, MainWindow *editor = nullptr);

    QStackedWidget *editors;
    QTabBar *documentTabs;
    bool tabPressed = false;
};

#endif
