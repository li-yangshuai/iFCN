#pragma once

#include "molecular/MolecularSimulation.h"
#include "MolecularPage.h"
#include <QUndoStack>
#include <memory>
#include <atomic>

class TabbedMainWindow;
class MolecularCanvas;
class QLabel;
class QListWidget;
class QComboBox;
class QTableWidget;
class QTabWidget;
class QSplitter;
class QProgressDialog;
class QProcess;
class QTemporaryDir;

class MolecularEditor final : public MolecularPage
{
    Q_OBJECT
public:
    MolecularEditor(TabbedMainWindow *host, QWidget *parent);
    ~MolecularEditor() override;
    QString documentName() const override;
    bool load(const QString &path) override;
    bool saveAs(const QString &path);
    bool maybeSave() override;
    const mol::Design &layoutData() const { return state.design; }
    const mol::Simulation &settings() const { return state.sim; }
    QString lastResult() const { return resultPath; }
    struct SampleSummary {
        int samples = 0, indeterminate = 0, differences = 0;
        int firstVector = 0, firstOutput = 0;
        QChar expected, observed;
        double maxResidual = 0;
    };
    const SampleSummary &sampleSummary() const { return sampled; }
    void place(const QString &id, QPoint origin, int replace = -1);
    void placeCell(QPoint position, int move = -1);
    enum class ModelUse { Preferences, ChargeTables, LiveScerpa };
    static bool configureModels(QWidget *parent, ModelUse use);
    void runSimulation();
    void runPlacement(const QString &source, bool verilog, int seconds);
    void routeDraft(const QByteArray &rtl);

signals:
    void calculationFinished(bool success);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    struct Document {
        mol::Design design;
        mol::Simulation sim;
        bool customWords = false;
    };
    friend class DocumentEdit;
    void buildActions();
    void buildPanels();
    void updateWorkspaceFont();
    void buildCellPage();
    void chooseCell(int index);
    QVector<mol::Site> cellBrush() const;
    void editSites(QVector<mol::Site> sites);
    void chooseFamily(int index);
    void showRules();
    void verifyLogic();
    void simulationSetup();
    void placementDialog();
    void startPlacement(QString source, bool verilog, int seconds, const QByteArray *draft);
    void openWaveform(const QString &path);
    void exportQll();
    bool save(bool choose);
    void refresh();
    void refreshInspector();
    void sync(Document &doc, const mol::Check &report);
    void apply(const Document &doc);
    void commit(const Document &doc, const QString &action);
    void removeSelected();
    void renamePin(int row);
    void reportError(const QString &message);
    void beginOperation(const QString &title);
    void endOperation(const QString &error);
    void showStatus(const QString &text);
    void editTiles(const QVector<mol::Placement> &tiles);
    TabbedMainWindow *host;
    MolecularCanvas *canvas = nullptr;
    QSplitter *splitter = nullptr;
    QTabWidget *libraryTabs = nullptr;
    QWidget *cellPage = nullptr;
    QListWidget *cellTypes = nullptr;
    QLabel *sideTitle = nullptr;
    QComboBox *cellSide = nullptr;
    QListWidget *families = nullptr;
    QComboBox *orientations = nullptr;
    QTableWidget *pins = nullptr;
    QLabel *metrics = nullptr, *ruleSummary = nullptr, *status = nullptr, *zoom = nullptr;
    QAction *selectTool = nullptr, *placeTool = nullptr, *lastWave = nullptr, *remove = nullptr;
    QAction *inspectorAction = nullptr;
    QUndoStack history;
    Document state;
    quint64 revision = 0;
    SampleSummary sampled;
    mol::Check rules;
    QString filePath, resultPath;
    QProgressDialog *progress = nullptr;
    std::shared_ptr<std::atomic_bool> cancelled;
    QProcess *router = nullptr;
    std::unique_ptr<QTemporaryDir> routingDir;
    int preferredLibraryWidth = 0;
    int preferredInspectorWidth = 0;
};
