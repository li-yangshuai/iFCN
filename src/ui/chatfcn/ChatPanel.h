#pragma once

#include <QWidget>
#include <QJsonArray>

class MainWindow;
class MolecularPage;
class QMainWindow;
class QAction;
class QDockWidget;
class QVBoxLayout;
class QCheckBox;
class QPlainTextEdit;
class QComboBox;
class QLabel;
class QTabWidget;
class QPushButton;
class QSpinBox;
class QTextEdit;

namespace chatfcn {
class ChatModel;
class Experiment;

class ChatPanel final : public QWidget
{
    Q_OBJECT
public:
    explicit ChatPanel(QMainWindow *owner, QWidget *parent = nullptr);
    static ChatPanel *createDock(QMainWindow *owner, QAction *toggle, QDockWidget *&dock);
    void resetDocument();
signals:
    void closeRequested();
    void draftRequested(const QString &source);
    void layoutRequested(const QString &path);

private:
    void resizeEvent(QResizeEvent *event) override;
    QWidget *chatPage();
    QWidget *draftPage();
    QWidget *experimentPage();
    void addMolecularTools(QVBoxLayout *layout);
    void showDesignReport();
    void openDraftTab();
    void reloadModels();
    void refresh();
    void send();
    void append(const QString &role, const QString &text);
    void run(bool inspect);
    void finish(const QJsonObject &result, const QString &directory);
    void replaceDraft(const QString &source);
    void requestReview();
    void stop();

    MainWindow *editor;
    MolecularPage *molecular;
    bool fpga;
    bool designSummary = false, designStale = false;
    QPushButton *refreshDesign = nullptr;
    ChatModel *model;
    Experiment *job;
    QTabWidget *tabs;
    QLabel *status, *stale, *emblem, *subtitle;
    QComboBox *modelChoices;
    QPushButton *settings, *cancel, *submit, *useReply, *loadEditor, *pin, *openDraft,
        *inspect, *execute, *review, *openLayout, *openWave, *folder;
    QTextEdit *log;
    QWidget *welcome, *attachments;
    QPlainTextEdit *prompt, *draft, *report;
    QCheckBox *attachDraft, *attachResult, *attachHistory, *energy;
    QComboBox *examples, *algorithm, *runs;
    QSpinBox *budget, *hold;
    QJsonArray history;
    QString question, proposal, reference, directory, testedSource, testedReference;
    bool asking = false;
};
}
