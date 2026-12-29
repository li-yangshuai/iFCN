#pragma once

#include <QMainWindow>

class MolecularPage : public QMainWindow
{
    Q_OBJECT
public:
    explicit MolecularPage(QWidget *parent);
    QWidget *tabSlot() const { return tabs; }
    virtual QString documentName() const = 0;
    virtual bool load(const QString &path) = 0;
    virtual bool maybeSave() = 0;
    static QString savePath(QWidget *parent, const QString &title, const QString &suggested,
                            const QString &filter, const QString &suffix);

signals:
    void titleChanged();
    void molecularDesignChanged();
    void documentReplaced();

protected:
    void closeEvent(QCloseEvent *event) override;
    void setupChat(QMenu *tools, QToolBar *bar, QAction *inspector, int threshold,
                   const QList<QAction *> &editActions, QWidget *library = nullptr);
    static void persist(const QString &path, const QByteArray &contents);
    QByteArray projectFileDigest;
    QWidget *tabs = nullptr;

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void toggleChat(bool visible);
    void fitPanels(int available, bool openingChat = false);
    QAction *chatAction = nullptr;
    QDockWidget *chatDock = nullptr;
    QAction *designInspector = nullptr;
    int inspectorThreshold = 0;
    QWidget *libraryPane = nullptr;
};
