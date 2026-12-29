#pragma once

#include "MolecularPage.h"
#include "molecular/Array32.h"
#include "molecular/Array32Compiler.h"
#include <QUndoStack>
#include <memory>

class Array32Canvas;
class Array32Schematic;
class TabbedMainWindow;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

class Array32Editor final : public MolecularPage
{
    Q_OBJECT
public:
    Array32Editor(TabbedMainWindow *host, QWidget *parent);
    ~Array32Editor() override;
    static bool recognizes(const QString &path);
    QString documentName() const override;
    bool load(const QString &path) override;
    bool saveAs(const QString &path);
    bool maybeSave() override;
    const QByteArray &configuration() const { return state.bits; }
    quint32 inputWord() const { return state.inputs; }
    const mol::fpga::ArrayCompilation *verifiedCompilation() const { return state.verified.get(); }
    void compileDraft(const QByteArray &rtl);

signals:
    void compilationFinished(bool success);

protected:
    void resizeEvent(QResizeEvent *) override;

private:
    friend class ArrayEdit;
    struct Document {
        QByteArray bits;
        quint32 inputs = 0;
        QString program;
        QString sourceFile;
        QStringList inputNames, outputNames;
        // Only the compiler can issue a verification result. Saving a file
        // preserves its pin order, but never makes a verification claim.
        std::shared_ptr<const mol::fpga::ArrayCompilation> verified;
    };
    void apply(const Document &doc);
    void commitInputs();
    void commit(const Document &doc, const QString &label);
    void change(QByteArray bits, const QString &label);
    void chooseProgram(int index);
    bool save(bool choose);
    void exportGeometry();
    void transferBits(bool write);
    void chooseVerilog();
    void planPasses();
    void compileVerilog(const QString &path);
    void startCompilation(const QString &path, const QByteArray &draft);
    void showPortMap();
    void updateReport();
    void updateTiming();
    void updateStatus();
    void error(const QString &message);
    void buildActions();
    void buildPanels();
    void refreshInspector();
    void selectBlock(int index);
    void selectOutput(int index);
    void showPhysical(int index);
    void setTruth(int truth);
    void setSwitch(int mode);
    void route(int bank, int source, int destination);
    void contextMenu(int index, QPoint pos);
    void showView(bool physical);
    void fit();
    void zoom(double factor);
    void scaleUi();

    TabbedMainWindow *host;
    Array32Schematic *logic;
    Array32Canvas *layoutView;
    QStackedWidget *views;
    QSplitter *splitter;
    QComboBox *program, *blocks;
    QLineEdit *input;
    QPushButton *align;
    QLabel *output, *timing, *status;
    QLabel *verification;
    QProgressBar *compileProgress;
    QToolButton *cancelCompile, *portMap;
    mol::fpga::MappingMode policy = mol::fpga::MappingMode::Optimized;
    QAction *useYosys = nullptr;
    QAction *compileAction = nullptr, *reportAction = nullptr;
    std::shared_ptr<std::atomic_bool> canceled;
    QVBoxLayout *properties;
    QAction *inspector, *physicalAction, *schematicAction;
    QUndoStack history;
    Document state;
    QString filePath;
    int selected = -1, selectedOutput = -1;
    bool exporting = false;
};
