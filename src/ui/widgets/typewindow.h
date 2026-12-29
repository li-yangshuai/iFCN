#pragma once

#include <QMainWindow>
#include <QVector>

class QComboBox;
class QLabel;
class QPushButton;
class QTableView;
class VectorModel;
namespace simon { class VectorTable; }

// One non-modal editor per design. Closing the window hides its working table.
class Typewindow final : public QMainWindow
{
    Q_OBJECT
public:
    explicit Typewindow(QWidget *parent, const QVector<QString> &names);
    ~Typewindow() override;
    void setInputs(const QVector<QString> &names);
    void setDesignName(const QString &name);
    void setCoherence(bool coherence);
    void setBusy(bool busy);
    bool canRun() const;
    void requireReview();
    bool needsReview() const { return review; }
    bool maybeSave();
    simon::VectorTable snapshot() const;

signals:
    void settingsRequested();
    void runRequested(bool coherence);

private slots:
    void loadDataFromFile(const QString &path);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void fitControls();
    void updateActions();
    void updateTitle();
    void selectVector(int index);
    int selectedVector() const;
    void insertVector(int index, bool duplicate = false);
    void pasteVectors();
    void showMessage(const QString &message, bool error = false);
    bool saveAs();

    VectorModel *model;
    QTableView *table;
    QComboBox *engine;
    QPushButton *run;
    QPushButton *settings;
    QLabel *summary;
    QLabel *hint;
    QLabel *fileLabel;
    QAction *openAction;
    QAction *saveAction;
    QAction *insertAction;
    QAction *beforeAction;
    QAction *duplicateAction;
    QAction *deleteAction;
    QAction *pasteAction;
    QAction *generateAction;
    QString filePath;
    QString designName;
    QString inputError;
    bool running = false;
    bool review = false;
    int scale = -1;
};
