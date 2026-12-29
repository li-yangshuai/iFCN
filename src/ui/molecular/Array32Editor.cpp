#include "ui/mainwindow/DesignFile.h"
#include "Array32Editor.h"
#include "Array32Experiments.h"
#include <QStandardPaths>
#include <QSettings>
#include "Array32Canvas.h"
#include "Array32Schematic.h"
#include "molecular/Array32Logic.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/WorkbenchIcons.h"
#include "ui/widgets/AlgorithmReferencesDialog.h"
#include "ui/widgets/ContactUsDialog.h"
#include "ui/widgets/PreferencesDialog.h"
#include "ui/widgets/UpdateDialog.h"
#include <QActionGroup>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStandardItemModel>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

using namespace mol::fpga;
using namespace ArrayUi;

namespace
{
// Scroll the inspector without loading a different design or changing the selection.
class InspectorComboBox final : public QComboBox
{
public:
    InspectorComboBox() { setFocusPolicy(Qt::StrongFocus); }

protected:
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};

QLabel *heading(const QString &name)
{
    auto *label = new QLabel(name);
    label->setStyleSheet("font-weight:600; padding:4px 0;");
    return label;
}
QString word(quint32 value)
{
    return QString::number(value, 16).rightJustified(8, '0').toUpper();
}
} // namespace

Array32Editor::Array32Editor(TabbedMainWindow *window, QWidget *parent) : MolecularPage(parent), host(window)
{
    setObjectName("array32Editor");
    setWindowTitle(tr("FPGA Array[*]"));
    history.setUndoLimit(250);
    buildPanels();
    buildActions();
    connect(&history, &QUndoStack::cleanChanged, this, [this](bool clean) {
        setWindowModified(!clean);
        emit titleChanged();
    });
    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this] { scaleUi(); });
    UiScale::onLanguageChanged(this, [this] {
        // Keep the active configuration and any ongoing compilation intact.
        updateTiming();
        updateReport();
        updateStatus();
        refreshInspector();
        logic->viewport()->update();
        layoutView->update();
    });
    selected = blockIndex("L0_0");
    apply({blankArray32(), 0, {}});
}

Array32Editor::~Array32Editor()
{
    if (canceled)
        canceled->store(true);
    history.disconnect(this);
}

void Array32Editor::buildPanels()
{
    splitter = new QSplitter;
    setCentralWidget(splitter);
    auto *center = new QWidget;
    auto *stack = new QVBoxLayout(center);
    stack->setContentsMargins(0, 0, 0, 0);
    stack->setSpacing(0);
    tabs = new QWidget;
    tabs->setFixedHeight(30);
    stack->addWidget(tabs);
    views = new QStackedWidget;
    logic = new Array32Schematic;
    layoutView = new Array32Canvas;
    views->addWidget(logic);
    views->addWidget(layoutView);
    stack->addWidget(views, 1);
    splitter->addWidget(center);

    auto *scroll = new QScrollArea;
    scroll->setFrameStyle(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setMinimumWidth(199);
    auto *panel = new QWidget;
    auto *column = new QVBoxLayout(panel);
    column->setContentsMargins(12, 8, 12, 8);
    column->setSpacing(6);
    column->addWidget(heading(tr("FPGA · 32 lanes")));
    program = new InspectorComboBox;
    program->setObjectName("arrayProgram");
    program->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    program->addItem(tr("Blank array"));
    for (const auto &entry : array32().programs)
        program->addItem(entry.name, entry.name);
    program->addItem(tr("Custom"));
    static_cast<QStandardItemModel *>(program->model())->item(program->count() - 1)->setEnabled(false);
    program->setToolTip(tr("Load a starting configuration. Undo restores your previous design."));
    column->addWidget(program);
    connect(program, QOverload<int>::of(&QComboBox::activated), this, &Array32Editor::chooseProgram);

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    input = new QLineEdit;
    input->setObjectName("arrayInputs");
    input->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9a-fA-F]{0,8}"), input));
    input->setToolTip(tr("32-bit hexadecimal value. PI0 is the least significant bit."));
    output = new QLabel;
    output->setObjectName("arrayOutputs");
    output->setTextInteractionFlags(Qt::TextSelectableByMouse);
    output->setToolTip(tr("Static logic levels. PO0 is the least significant bit."));
    form->addRow(tr("PI · hex"), input);
    form->addRow(tr("PO · hex"), output);
    column->addLayout(form);
    // A completed compile would otherwise overwrite a still-focused PI edit.
    connect(input, &QLineEdit::textEdited, this, [this] {
        if (canceled)
            canceled->store(true);
    });
    connect(input, &QLineEdit::editingFinished, this, &Array32Editor::commitInputs);
    timing = new QLabel;
    timing->setWordWrap(true);
    column->addWidget(timing);
    verification = new QLabel;
    verification->setObjectName("arrayVerification");
    verification->setWordWrap(true);
    verification->setTextFormat(Qt::PlainText);
    verification->setTextInteractionFlags(Qt::TextSelectableByMouse);
    column->addWidget(verification);
    align = new QPushButton(tr("Align Delays"));
    align->setObjectName("alignArrayDelays");
    connect(align, &QPushButton::clicked, this, [this] {
        auto bits = state.bits;
        alignArray32Delays(bits);
        change(bits, tr("Align Delays"));
    });
    column->addWidget(align);
    column->addWidget(heading(tr("Selected block")));
    blocks = new InspectorComboBox;
    blocks->setObjectName("arrayBlocks");
    blocks->setEditable(true);
    blocks->setInsertPolicy(QComboBox::NoInsert);
    blocks->setMaxVisibleItems(14);
    blocks->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    blocks->setToolTip(tr("Find a LUT, switch, crossover or output by name."));
    for (const auto &kind : {"lut", "sw", "cross"}) {
        for (int i = 0; i < array32().blocks.size(); ++i) {
            const auto &b = array32().blocks[i];
            if (b.kind == kind)
                blocks->addItem(b.name, i);
        }
    }
    for (int i = 0; i < 32; ++i)
        blocks->addItem(destinationName(4, i), -i - 1);
    column->addWidget(blocks);
    connect(blocks, QOverload<int>::of(&QComboBox::activated), this, [this](int i) {
        if (i < 0)
            return;
        const int idx = blocks->itemData(i).toInt();
        if (idx < 0) {
            showView(false);
            selectOutput(-idx - 1);
        } else if (views->currentWidget() == layoutView || array32().blocks[idx].kind != "lut")
            showPhysical(idx);
        else
            selectBlock(idx);
    });
    properties = new QVBoxLayout;
    column->addLayout(properties);
    column->addStretch();
    scroll->setWidget(panel);
    splitter->addWidget(scroll);
    splitter->setCollapsible(0, false);
    splitter->setStretchFactor(0, 1);
    splitter->setSizes({1000, qMax(265, UiScale::px(275))});

    status = new QLabel;
    status->setObjectName("arrayStatus");
    status->setTextFormat(Qt::PlainText);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status->setStyleSheet("color:white;padding:4px 8px;");
    statusBar()->addWidget(status, 1);
    statusBar()->setSizeGripEnabled(false);
    compileProgress = new QProgressBar;
    compileProgress->setObjectName("arrayCompileProgress");
    compileProgress->setAccessibleName(tr("Compile Verilog"));
    compileProgress->setRange(0, 100);
    cancelCompile = new QToolButton;
    cancelCompile->setObjectName("arrayCompileCancel");
    cancelCompile->setText(tr("Cancel"));
    portMap = new QToolButton;
    portMap->setObjectName("arrayPortMap");
    cancelCompile->hide();
    portMap->hide();
    compileProgress->hide();
    statusBar()->addPermanentWidget(compileProgress);
    statusBar()->addPermanentWidget(cancelCompile);
    statusBar()->addPermanentWidget(portMap);
    connect(cancelCompile, &QToolButton::clicked, this, [this] {
        if (canceled) {
            canceled->store(true);
            cancelCompile->setEnabled(false);
            status->setText(tr("Canceling compilation…"));
        }
    });
    connect(logic, &Array32Schematic::hint, this, [this](const QString &text) {
        if (!canceled)
            status->setText(text.isEmpty() ? status->toolTip() : text);
    });
    connect(logic, &Array32Schematic::inputToggled, this, [this](int index) {
        auto next = state;
        next.inputs ^= 1u << index;
        commit(next, tr("Toggle input"));
    });
    connect(logic, &Array32Schematic::blockClicked, this, &Array32Editor::selectBlock);
    connect(logic, &Array32Schematic::outputClicked, this, &Array32Editor::selectOutput);
    connect(logic, &Array32Schematic::connectPins, this, &Array32Editor::route);
    connect(logic, &Array32Schematic::blockMenuRequested, this, &Array32Editor::contextMenu);
    connect(layoutView, &Array32Canvas::padToggleRequested, this, [this](const QString &name) {
        if (name.startsWith("PI")) {
            auto next = state;
            next.inputs ^= 1u << name.mid(2).toInt();
            commit(next, tr("Toggle input"));
            return;
        }
        const int index = array32().controls.indexOf(name);
        if (index < 0)
            return;
        auto bits = state.bits;
        setBit(bits, index, !bit(bits, index));
        if (name.startsWith('S'))
            updateRouteDelays(bits, state.bits);
        change(bits, tr("Set %1").arg(name));
    });
    connect(layoutView, &Array32Canvas::blockClicked, this, &Array32Editor::selectBlock);
    connect(layoutView, &Array32Canvas::blockMenuRequested, this, &Array32Editor::contextMenu);
}

void Array32Editor::buildActions()
{
    auto *file = menuBar()->addMenu(tr("&File"));
    auto *create = file->addMenu(tr("&New"));
    create->addAction(tr("FCN · QCA Design"), host, &TabbedMainWindow::openNewTab);
    create->addAction(
        tr("MolFCN · SIM(7) Design"), this, [this] { host->openMolecularTab(); }, QKeySequence("Ctrl+Shift+N"));
    create->addAction(tr("MolFCN · 2×2 Switch"), this,
                      [this] { host->openMolecularTab(":/molecular/examples/switch_2x2.qll"); });
    auto *newDoc = create->addAction(
        tr("MolFCN · 32-lane FPGA"), this, [this] { host->openArray32Tab(); }, QKeySequence::New);
    newDoc->setObjectName("newArray32");
    file->addAction(
        tr("&Open"), this,
        [this] {
            const auto path = DesignFile::chooseDesign(this);
            if (!path.isEmpty())
                host->openFileInNewTab(path);
        },
        QKeySequence::Open);
    file->addAction(tr("&Save"), this, [this] { save(false); }, QKeySequence::Save);
    file->addAction(tr("Save &As…"), this, [this] { save(true); }, QKeySequence::SaveAs);
    file->addSeparator();
    file->addAction(tr("Import Configuration…"), this, [this] { transferBits(false); });
    file->addAction(tr("Export Configuration…"), this, [this] { transferBits(true); });
    file->addAction(tr("Export fixed geometry only (725 MB)"), this, &Array32Editor::exportGeometry);
    auto *edit = menuBar()->addMenu(tr("&Edit"));
    auto *undo = new QAction(this);
    auto *redo = new QAction(this);
    // Toolbar buttons do not take focus. Treat an unfinished PI edit as the
    // latest command so undo can restore it without changing the program.
    const auto updateHistory = [this, undo, redo] {
        const bool pending = input->text().toUInt(nullptr, 16) != state.inputs;
        const QString previous = pending ? tr("Set inputs") : history.undoText();
        const QString next = pending ? QString() : history.redoText();
        undo->setText((tr("Undo") + ' ' + previous).trimmed());
        redo->setText((tr("Redo") + ' ' + next).trimmed());
        undo->setEnabled(pending || history.canUndo());
        redo->setEnabled(!pending && history.canRedo());
    };
    connect(input, &QLineEdit::textChanged, this, updateHistory);
    connect(&history, &QUndoStack::indexChanged, this, updateHistory);
    UiScale::onLanguageChanged(this, updateHistory);
    updateHistory();
    connect(undo, &QAction::triggered, this, [this] {
        commitInputs();
        history.undo();
    });
    connect(redo, &QAction::triggered, &history, &QUndoStack::redo);
    undo->setObjectName("arrayUndo");
    redo->setObjectName("arrayRedo");
    undo->setShortcut(QKeySequence::Undo);
    redo->setShortcuts(QKeySequence::Redo);
    WorkbenchIcons::line(undo, "M9 5L3 11l6 6M4 11h10c4 0 7 2 7 8");
    WorkbenchIcons::line(redo, "M15 5l6 6-6 6M20 11H10c-4 0-7 2-7 8");
    edit->addActions({undo, redo});
    auto *view = menuBar()->addMenu(tr("&View"));
    auto *mode = new QActionGroup(this);
    schematicAction = mode->addAction(tr("Logic Design"));
    physicalAction = mode->addAction(tr("SIM(7) Layout"));
    schematicAction->setToolTip(tr("Edit LUT functions and connect signals between banks."));
    physicalAction->setToolTip(tr("Inspect switches and molecules. Zoom in and right-click a pad to edit it."));
    schematicAction->setObjectName("arrayLogic");
    physicalAction->setObjectName("arrayPhysical");
    for (auto *action : mode->actions())
        action->setCheckable(true);
    view->addActions(mode->actions());
    connect(schematicAction, &QAction::triggered, this, [this] { showView(false); });
    connect(physicalAction, &QAction::triggered, this, [this] { showView(true); });
    auto *allRoutes = view->addAction(tr("Show Unused Connections"));
    allRoutes->setObjectName("arrayAllRoutes");
    allRoutes->setCheckable(true);
    allRoutes->setChecked(UiScale::settings().value("array32/showAllRoutes", false).toBool());
    logic->setShowAllRoutes(allRoutes->isChecked());
    connect(allRoutes, &QAction::toggled, this, [this](bool enabled) {
        logic->setShowAllRoutes(enabled);
        UiScale::settings().setValue("array32/showAllRoutes", enabled);
    });
    inspector = PreferencesDialog::addInspector(view, splitter->widget(1), "array32Inspector");
    PreferencesDialog::addToEditMenu(this, edit, {inspector});
    view->addSeparator();
    auto *smaller = view->addAction(tr("Zoom Out"), this, [this] { zoom(1 / 1.25); });
    auto *larger = view->addAction(tr("Zoom In"), this, [this] { zoom(1.25); });
    WorkbenchIcons::line(smaller, "M4 12h16");
    WorkbenchIcons::line(larger, "M4 12h16M12 4v16");
    auto *fitAction = view->addAction(tr("Fit"), this, &Array32Editor::fit, Qt::Key_F);
    auto *banks = view->addMenu(tr("Focus bank"));
    for (int b = 0; b < 5; ++b) {
        const auto title = [b] { return b == 4 ? tr("Output network") : tr("Bank %1").arg(b); };
        auto *action = banks->addAction(title(), this, [this, b] {
            showView(true);
            layoutView->focusBank(b);
        });
        UiScale::onLanguageChanged(action, [action, title] { action->setText(title()); });
    }

    auto *tools = menuBar()->addMenu(tr("&Tools"));
    compileAction = tools->addAction(tr("Compile Verilog…"), this, &Array32Editor::chooseVerilog);
    compileAction->setObjectName("arrayCompileVerilog");
    compileAction->setToolTip(tr("Map one scalar combinational module to Array32, then verify its outputs. "
                                 "Undo restores your previous design."));
    auto *mapping = tools->addMenu(tr("Mapping Strategy"));
    auto *policies = new QActionGroup(this);
    const auto saved = UiScale::settings().value("array32/mapping", 0).toInt();
    auto option = [&](MappingMode mode, const QString &title) {
        auto *action = mapping->addAction(title);
        action->setCheckable(true);
        policies->addAction(action);
        if (int(mode) == saved || !policies->checkedAction()) {
            policy = mode;
            action->setChecked(true);
        }
        connect(action, &QAction::triggered, this, [this, mode] {
            policy = mode;
            UiScale::settings().setValue("array32/mapping", int(mode));
        });
    };
    option(MappingMode::Optimized, tr("Reduce crossings (VNS)"));
    option(MappingMode::LegalSearch, tr("Search for a legal placement"));
    option(MappingMode::FixedOrder, tr("Keep fixed order"));
    mapping->addSeparator();
    useYosys = mapping->addAction(tr("Synthesize with Yosys + ABC"));
    useYosys->setObjectName("arrayUseYosys");
    useYosys->setCheckable(true);
    const auto yosys = QStandardPaths::findExecutable(qEnvironmentVariable("YOSYS", "yosys"));
    useYosys->setEnabled(!yosys.isEmpty());
    useYosys->setChecked(!yosys.isEmpty() && UiScale::settings().value("array32/yosys", true).toBool());
    connect(useYosys, &QAction::triggered, this,
            [](bool on) { UiScale::settings().setValue("array32/yosys", on); });
    mapping->setToolTipsVisible(true);
    useYosys->setToolTip(yosys.isEmpty() ? tr("Install Yosys with ABC to use the paper’s synthesis flow.")
                                         : yosys);
    tools->addAction(tr("Plan Multipass Execution…"), this, &Array32Editor::planPasses)
        ->setObjectName("arrayPlanPasses");
    auto *experiments = tools->addAction(tr("Array Experiments…"), this, [this] {
        showArray32Experiments(this, state.bits, state.inputNames, state.outputNames);
    });
    experiments->setObjectName("arrayExperiments");
    experiments->setToolTip(tr("Compare delay matching, crossing counts and multipass I/O."));
    tools->addSeparator();
    reportAction = tools->addAction(tr("Port Map…"), this, &Array32Editor::showPortMap);
    reportAction->setObjectName("arrayPortMapAction");
    reportAction->setToolTip(tr("Check the physical pin order and current logic levels."));
    portMap->setDefaultAction(reportAction);
    portMap->setToolButtonStyle(Qt::ToolButtonTextOnly);
    auto *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("Designing with Array32"), this, [this] {
        QMessageBox::information(
            this, tr("Designing with Array32"),
            tr("Click a LUT to edit its function. Drag a source pin to an input in the next bank. "
               "For a two-input gate, drive A0 and A1 with the same signal. B selects which A input is "
               "read.\n\n"
               "Click PI labels to toggle inputs. PO shows static logic levels. Switch to SIM(7) Layout to "
               "edit individual switches or inspect molecules. "
               "Save the project to keep your configuration and input word."));
    });
    help->addAction(tr("Research Timeline"), this, [this] {
        AlgorithmReferencesDialog(this, AlgorithmReferencesDialog::Track::Molecular).exec();
    })->setObjectName("algorithmReferences");
    help->addAction(tr("Contact Us"), this, [this] { ContactUsDialog(this).exec(); });
    help->addAction(tr("Check for Updates…"), this, [this] { UpdateDialog::check(this); });
    auto *bar = addToolBar(tr("FPGA Array"));
    bar->setMovable(false);
    bar->addActions({undo, redo});
    setupChat(tools, bar, inspector, 670, {undo, redo});
    bar->addSeparator();
    bar->addAction(compileAction);
    bar->addAction(experiments);
    bar->widgetForAction(compileAction)->setObjectName("primaryAlgorithmButton");
    bar->addSeparator();
    bar->addActions(mode->actions());
    bar->addSeparator();
    bar->addActions({smaller, larger, fitAction});
    auto *jump = new QToolButton;
    jump->setMenu(banks);
    jump->setText(banks->title());
    jump->setStyleSheet("QToolButton { padding-right: 18px; }");
    jump->setPopupMode(QToolButton::InstantPopup);
    bar->addWidget(jump);
    bar->addSeparator();
    inspector->setIconText(tr("Inspector"));
    bar->addAction(inspector);
    showView(false);
}

void Array32Editor::showView(bool physical)
{
    views->setCurrentIndex(physical ? 1 : 0);
    (physical ? physicalAction : schematicAction)->setChecked(true);
    updateStatus();
}

void Array32Editor::updateStatus()
{
    if (canceled)
        return;
    const bool physical = physicalAction->isChecked();
    QString text =
        physical ? tr("%1 tiles · %2 sites · 400 switches · Double-click to focus a block")
                       .arg(QLocale().toString(array32().tileCount), QLocale().toString(array32().siteCount))
                 : tr("32 LUTs · Drag pins to connect. Click PI to toggle. Right-click a LUT to program it.");
    if (!physical && !state.sourceFile.isEmpty())
        text = verification->text().section('\n', 0, 0) + " · " + state.sourceFile;
    status->setToolTip(text);
    status->setText(text);
}

void Array32Editor::fit()
{
    if (physicalAction->isChecked())
        layoutView->fit();
    else
        logic->fit();
}

void Array32Editor::zoom(double factor)
{
    if (physicalAction->isChecked())
        layoutView->zoom(factor);
    else
        logic->zoom(factor);
}

void Array32Editor::selectBlock(int index)
{
    if (index < 0 || index >= array32().blocks.size())
        return;
    selected = index;
    selectedOutput = -1;
    blocks->setCurrentIndex(blocks->findData(index));
    logic->select(index, -1);
    layoutView->selectBlock(index);
    refreshInspector();
}

void Array32Editor::selectOutput(int index)
{
    selected = -1;
    selectedOutput = index;
    blocks->setCurrentIndex(blocks->findData(-index - 1));
    logic->select(-1, index);
    layoutView->selectBlock(-1);
    refreshInspector();
}

void Array32Editor::showPhysical(int index)
{
    showView(true);
    selectBlock(index);
    layoutView->focusBlock(index);
}

void Array32Editor::chooseProgram(int index)
{
    if (index == 0)
        commit({blankArray32(), 0, {}}, tr("Blank array"));
    else if (index > 0 && index <= array32().programs.size()) {
        const auto &preset = array32().programs[index - 1];
        commit({preset.matched, 0, preset.name}, tr("Load %1").arg(preset.name));
    }
}

void Array32Editor::commitInputs()
{
    // Save and close shortcuts can run while the line edit still has focus.
    if (input->text() == word(state.inputs))
        return;
    auto next = state;
    next.inputs = input->text().toUInt(nullptr, 16);
    input->setText(word(next.inputs));
    commit(next, tr("Set inputs"));
}

void Array32Editor::apply(const Document &doc)
{
    // An edit made while the background compiler runs always takes precedence.
    if (canceled)
        canceled->store(true);
    state = doc;
    quint32 levels = 0;
    const auto po = evaluateArray32(state.bits, state.inputs, &levels);
    int index = state.bits == blankArray32() && state.program.isEmpty() && state.sourceFile.isEmpty()
                    ? 0
                    : program->count() - 1;
    for (int i = 0; i < array32().programs.size(); ++i) {
        const auto &preset = array32().programs[i];
        if (preset.name != state.program)
            continue;
        if (preset.matched == state.bits)
            index = i + 1;
        state.inputNames = preset.inputs;
        state.outputNames = preset.outputs;
    }
    program->setItemText(program->count() - 1, state.sourceFile.isEmpty() ? tr("Custom") : state.sourceFile);
    program->setCurrentIndex(index);
    input->setText(word(state.inputs));
    output->setText(word(po));
    logic->setDesign(state.bits, state.inputs, po, levels, state.inputNames, state.outputNames);
    layoutView->setConfiguration(state.bits);
    layoutView->setPortValues(state.inputs, po);
    updateTiming();
    updateReport();
    updateStatus();
    if (selectedOutput >= 0)
        selectOutput(selectedOutput);
    else
        selectBlock(selected);
    emit molecularDesignChanged();
}

void Array32Editor::updateTiming()
{
    const int mismatch = array32DelayMismatches(state.bits);
    timing->setText(mismatch ? tr("Static only · %1 unmatched delays").arg(mismatch)
                             : tr("Static logic · Delays aligned"));
    timing->setToolTip(
        tr("Target read cycle %1. Static values do not model transient propagation.").arg(array32().latency));
    align->setVisible(mismatch > 0);
}

void Array32Editor::route(int bank, int source, int destination)
{
    if (source < 0 || source >= 32)
        return;
    auto bits = state.bits;
    routeArray32(bits, bank, source, destination);
    if (bits != state.bits) {
        QStringList affected;
        for (int d = 0; d < 32; ++d) {
            if (d == destination || (bank < 4 && d % 4 == 3))
                continue;
            const int from = array32Source(state.bits, bank, d);
            const int to = array32Source(bits, bank, d);
            if (from != to)
                affected << QString("%1    %2 → %3")
                                .arg(destinationName(bank, d), sourceName(bank, from), sourceName(bank, to));
        }
        if (!affected.isEmpty()) {
            QMessageBox warning(
                QMessageBox::Question, tr("Shared switches"),
                tr("This route also changes %1 other connections. Apply all changes?").arg(affected.size()),
                QMessageBox::Apply | QMessageBox::Cancel, this);
            warning.setInformativeText(affected.mid(0, 6).join("\n"));
            if (affected.size() > 6)
                warning.setDetailedText(affected.join("\n"));
            warning.setDefaultButton(QMessageBox::Cancel);
            if (warning.exec() != QMessageBox::Apply) {
                refreshInspector();
                return;
            }
        }
        updateRouteDelays(bits, state.bits);
        change(bits, tr("Connect %1 to %2").arg(sourceName(bank, source), destinationName(bank, destination)));
    }
    if (bank == 4)
        selectOutput(destination);
    else
        selectBlock(blockIndex(lutName(bank, destination / 4)));
}

void Array32Editor::scaleUi()
{
    const int scale = UiScale::workspacePercent(size());
    setFont(UiScale::uiFont(scale));
    if (auto *bar = findChild<QToolBar *>())
        bar->setIconSize(QSize(1, 1) * UiScale::px(width() < 850 ? 16 : 21, scale));
    if (compileAction) {
        compileAction->setIconText(width() < UiScale::px(670, scale) ? tr("Compile…") : tr("Compile Verilog…"));
        compileProgress->setMaximumWidth(qBound(80, width() / 5, UiScale::px(180, scale)));
        const auto style = UiScale::style("QToolButton { color:@statusText; padding:1px 6px; } "
                                          "QToolButton:hover { background:@statusHover; }",
                                          scale);
        for (auto *button : {cancelCompile, portMap})
            if (button->styleSheet() != style)
                button->setStyleSheet(style);
    }
}

void Array32Editor::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    scaleUi();
}
