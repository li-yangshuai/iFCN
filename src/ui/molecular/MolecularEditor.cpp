#include "ui/mainwindow/DesignFile.h"
#include "MolecularEditor.h"
#include "MolecularCanvas.h"
#include "MolecularComparison.h"
#include "FabricVoltageDialog.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/WorkbenchIcons.h"
#include "ui/widgets/AlgorithmReferencesDialog.h"
#include "ui/widgets/ContactUsDialog.h"
#include "ui/widgets/PreferencesDialog.h"
#include "ui/widgets/UpdateDialog.h"
#include "ui/widgets/waveformwindow.h"
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSplitter>
#include <QStatusBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace
{
QString category(const mol::Tile &tile)
{
    return tile.id.contains("Lwire", Qt::CaseInsensitive) ? "TURN" : tile.kind;
}

// The checker also supplies English diagnostics to the command-line tools.
// Localize the display copy only, preserving coordinates and arrival cycles.
QString issueText(const QString &message)
{
    static const QRegularExpression timing(QStringLiteral(
        R"(^Unbalanced input timing at (\(-?\d+, -?\d+\)) \(cycles (\d+) and (\d+)\)\.$)"));
    const auto match = timing.match(message);
    if (match.hasMatch())
        return QObject::tr("Unbalanced input timing at %1 (cycles %2 and %3).")
            .arg(match.captured(1), match.captured(2), match.captured(3));
    return QCoreApplication::translate("MolecularDesign", message.toUtf8().constData());
}

QString issueDetails(QStringList errors)
{
    for (auto &error : errors)
        error = issueText(error);
    return errors.join('\n');
}

QLabel *heading(const QString &text)
{
    auto *label = new QLabel(text);
    label->setStyleSheet("font-weight:600; padding: 4px 1px;");
    return label;
}
} // namespace

MolecularEditor::MolecularEditor(TabbedMainWindow *window, QWidget *parent)
    : MolecularPage(parent), host(window)
{
    setObjectName("molecularEditor");
    setWindowTitle(tr("Molecular Design[*]"));
    history.setUndoLimit(50);
    buildPanels();
    buildActions();
    connect(&history, &QUndoStack::cleanChanged, this, [this](bool clean) {
        setWindowModified(!clean);
        emit titleChanged();
    });
    connect(canvas, &MolecularCanvas::placed, this, &MolecularEditor::place);
    connect(canvas, &MolecularCanvas::deleteRequested, this, &MolecularEditor::removeSelected);
    connect(canvas, &MolecularCanvas::selectionChanged, this,
            [this](int index) { remove->setEnabled(index >= 0); });
    connect(canvas, &MolecularCanvas::selectRequested, selectTool, &QAction::trigger);
    connect(canvas, &MolecularCanvas::zoomChanged, this,
            [this](int value) { zoom->setText(value > 0 ? QString::number(value) + "%" : "<1%"); });
    connect(families, &QListWidget::currentRowChanged, this, &MolecularEditor::chooseFamily);
    connect(families, &QListWidget::itemClicked, this, [this] { placeTool->trigger(); });
    connect(orientations, QOverload<int>::of(&QComboBox::activated), this, [this] { placeTool->trigger(); });
    connect(pins, &QTableWidget::cellDoubleClicked, this, &MolecularEditor::renamePin);
    families->setCurrentRow(0);
    selectTool->trigger();
    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this] {
        setFont(UiScale::uiFont(UiScale::workspacePercent(size())));
        families->setIconSize(QSize(1, 1) * UiScale::px(36));
    });
    UiScale::onLanguageChanged(this, [this] {
        const bool showingIssue = !rules.errors.isEmpty() &&
                                  status->toolTip() == ruleSummary->toolTip().section('\n', 0, 0);
        refreshInspector();
        showStatus(showingIssue ? issueText(rules.errors.first()) : status->toolTip());
        canvas->update();
    });
    apply({});
}

MolecularEditor::~MolecularEditor()
{
    // QUndoStack clears itself during destruction. By then sibling tabs
    // and our document name may already have been released.
    history.disconnect(this);
    if (cancelled)
        cancelled->store(true);
    if (router) {
        router->disconnect(this);
        router->closeWriteChannel();
        if (!router->waitForFinished(1500)) {
            router->kill();
            router->waitForFinished(1000);
        }
    }
}

void MolecularEditor::buildPanels()
{
    splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(3);
    setCentralWidget(splitter);
    auto *left = new QWidget;
    auto *palette = new QVBoxLayout(left);
    palette->setContentsMargins(7, 4, 7, 8);
    palette->addWidget(heading(tr("SIM(7) Library")));
    families = new QListWidget;
    families->setObjectName("molecularLibrary");
    families->setIconSize(QSize(36, 36));
    families->setSpacing(2);
    families->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    families->setMinimumWidth(102);
    families->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    families->setStyleSheet("QListWidget::item { padding: 4px; }");
    const QVector<QPair<QString, QString>> entries{
        {"AND", "AND"},       {"OR", "OR"},         {"MAJ", tr("Majority")}, {"INV", tr("Inverter")},
        {"WIRE", tr("Wire")}, {"TURN", tr("Bend")}, {"FANOUT", tr("Fanout")}};
    for (const auto &entry : entries) {
        for (const auto &tile : mol::library()) {
            if (category(tile) != entry.first)
                continue;
            auto *item = new QListWidgetItem(MolecularCanvas::preview(tile), entry.second, families);
            item->setData(Qt::UserRole, entry.first);
            break;
        }
    }
    const auto familyTips = [this] {
        for (int i = 0; i < families->count(); ++i) {
            auto *item = families->item(i);
            item->setToolTip(tr("Place a %1 cell on the four-phase grid").arg(item->text()));
        }
    };
    familyTips();
    UiScale::onLanguageChanged(families, familyTips);
    palette->addWidget(families, 1);
    palette->addWidget(heading(tr("Port direction")));
    orientations = new QComboBox;
    orientations->setObjectName("molecularOrientation");
    orientations->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    orientations->setMinimumContentsLength(5);
    orientations->setIconSize(QSize(26, 26));
    orientations->setToolTip(tr("Input sides → output sides. N, E, S and W denote the four sides."));
    palette->addWidget(orientations);
    auto *rotate = new QPushButton(tr("Next orientation"));
    rotate->setToolTip(tr("Cycle through the available SIM(7) templates (R)"));
    rotate->setShortcut(Qt::Key_R);
    connect(rotate, &QPushButton::clicked, this, [this] {
        if (!orientations->count() || !placeTool->isEnabled())
            return;
        orientations->setCurrentIndex((orientations->currentIndex() + 1) % orientations->count());
        placeTool->trigger();
    });
    palette->addWidget(rotate);
    splitter->addWidget(left);
    auto *middle = new QWidget;
    auto *stack = new QVBoxLayout(middle);
    stack->setContentsMargins(0, 0, 0, 0);
    stack->setSpacing(0);
    tabs = new QWidget;
    tabs->setFixedHeight(30);
    stack->addWidget(tabs);
    canvas = new MolecularCanvas;
    stack->addWidget(canvas, 1);
    splitter->addWidget(middle);
    auto *right = new QWidget;
    right->setMinimumWidth(155);
    auto *inspector = new QVBoxLayout(right);
    inspector->setContentsMargins(8, 4, 8, 8);
    inspector->addWidget(heading(tr("Molecular Design")));
    metrics = new QLabel;
    metrics->setTextFormat(Qt::PlainText);
    metrics->setWordWrap(true);
    inspector->addWidget(metrics);
    auto *phases = new QHBoxLayout;
    const QStringList inks{"#187c76", "#3261b6", "#8958bc", "#a95916"};
    for (int i = 0; i < 4; ++i) {
        auto *label = new QLabel(QString("φ%1").arg(i));
        label->setAlignment(Qt::AlignCenter);
        const auto phaseTip = [label, i] { label->setToolTip(tr("Clock phase %1").arg(i)); };
        phaseTip();
        UiScale::onLanguageChanged(label, phaseTip);
        label->setStyleSheet(
            QString("background:%1; color:white; padding:3px; border-radius:2px;").arg(inks[i]));
        phases->addWidget(label);
    }
    inspector->addLayout(phases);
    inspector->addWidget(heading(tr("Ports")));
    pins = new QTableWidget(0, 3);
    pins->setObjectName("molecularPorts");
    pins->setHorizontalHeaderLabels({tr("Port"), tr("Type"), tr("Cycles")});
    pins->horizontalHeader()->setMinimumSectionSize(38);
    pins->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    pins->verticalHeader()->hide();
    pins->setEditTriggers(QAbstractItemView::NoEditTriggers);
    pins->setSelectionBehavior(QAbstractItemView::SelectRows);
    pins->setToolTip(tr("Double-click a port to rename both lanes."));
    inspector->addWidget(pins, 1);
    ruleSummary = new QLabel;
    ruleSummary->setTextFormat(Qt::PlainText);
    ruleSummary->setWordWrap(true);
    inspector->addWidget(ruleSummary);
    auto *check = new QPushButton(tr("Check Design"));
    connect(check, &QPushButton::clicked, this, &MolecularEditor::showRules);
    inspector->addWidget(check);
    splitter->addWidget(right);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({UiScale::px(162), 800, UiScale::px(225)});
    status = new QLabel;
    status->setObjectName("molecularStatus");
    status->setTextFormat(Qt::PlainText);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status->setStyleSheet("color:white; padding: 4px 9px;");
    statusBar()->addWidget(status, 1);
    statusBar()->setSizeGripEnabled(false);
    zoom = new QLabel("100%");
    zoom->setStyleSheet("color:white; padding: 4px 9px;");
    statusBar()->addPermanentWidget(zoom);
}

void MolecularEditor::buildActions()
{
    auto *file = menuBar()->addMenu(tr("&File"));
    auto *create = file->addMenu(tr("&New"));
    create->addAction(tr("FCN · QCA Design"), host, &TabbedMainWindow::openNewTab, QKeySequence::New);
    create->addAction(
        tr("MolFCN · SIM(7) Design"), this, [this] { host->openMolecularTab(); },
        QKeySequence("Ctrl+Shift+N"));
    create
        ->addAction(tr("MolFCN · 2×2 Switch"), this,
                    [this] { host->openMolecularTab(":/molecular/examples/switch_2x2.qll"); })
        ->setObjectName("newMolecularSwitch");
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
    file->addAction(tr("Export QLL Geometry…"), this, &MolecularEditor::exportQll);
    file->addSeparator();
    file->addAction(tr("Molecular Models…"), this, &MolecularEditor::modelPreferences);
    auto *edit = menuBar()->addMenu(tr("&Edit"));
    auto *undo = history.createUndoAction(this, tr("Undo"));
    auto *redo = history.createRedoAction(this, tr("Redo"));
    undo->setShortcut(QKeySequence::Undo);
    redo->setShortcuts(QKeySequence::Redo);
    WorkbenchIcons::line(undo, "M9 5L3 11l6 6M4 11h10c4 0 7 2 7 8");
    WorkbenchIcons::line(redo, "M15 5l6 6-6 6M20 11H10c-4 0-7 2-7 8");
    edit->addActions({undo, redo});
    remove = edit->addAction(tr("Delete Cell"), this, &MolecularEditor::removeSelected, QKeySequence::Delete);
    auto *view = menuBar()->addMenu(tr("&View"));
    auto *grid = view->addAction(tr("Grid"), canvas, &MolecularCanvas::setGrid);
    grid->setCheckable(true);
    grid->setChecked(true);
    inspectorAction = PreferencesDialog::addInspector(view, splitter->widget(2), "molecularInspector");
    PreferencesDialog::addToEditMenu(this, edit, {inspectorAction});
    auto *fit = view->addAction(tr("Fit"), canvas, &MolecularCanvas::fit, Qt::Key_F);
    auto *smaller = view->addAction(tr("Zoom Out"), this, [this] { canvas->zoom(0.8); });
    auto *larger = view->addAction(tr("Zoom In"), this, [this] { canvas->zoom(1.25); });
    WorkbenchIcons::line(smaller, "M4 12h16");
    WorkbenchIcons::line(larger, "M4 12h16M12 4v16");
    auto *tools = menuBar()->addMenu(tr("&Tools"));
    auto *route = tools->addAction(tr("Place && Route…"), this, &MolecularEditor::placementDialog);
    route->setObjectName("molecularPlacement");
    WorkbenchIcons::line(route, "M3 4h5v5H3zM16 15h5v5h-5zM8 6h5v11h3M3 18h5v-5h4M16 6h5");
    route->setToolTip(tr("Route a combinational Verilog design or SIM(7) reference circuit."));
    tools->addAction(tr("Check Design"), this, &MolecularEditor::showRules);
    auto *sim = menuBar()->addMenu(tr("&Simulation"));
    sim->addAction(tr("Digital Verification…"), this, &MolecularEditor::verifyLogic)
        ->setObjectName("molecularVerification");
    sim->addAction(tr("Molecular Simulation…"), this, &MolecularEditor::simulationSetup, Qt::Key_F5)
        ->setObjectName("molecularSimulation");
    auto *adaptive = sim->addAction(UiScale::bilingual("PULSE Simulation (CPU/GPU)…", "PULSE 仿真（CPU/GPU）…"),
                                    this, [this] { showAdaptiveSimulation(this); });
    adaptive->setObjectName("molecularAdaptiveSimulation");
    adaptive->setIconText("PULSE");
    adaptive->setToolTip(UiScale::bilingual("Run PULSE on this DB17 design using automatic, CPU or GPU execution.",
                                  "使用 PULSE 仿真当前 DB17 电路，支持自动选择、CPU 和 GPU。"));
    WorkbenchIcons::line(adaptive, "M5 5H19V19H5ZM9 2V5M15 2V5M9 19V22M15 19V22"
                                   "M2 9H5M2 15H5M19 9H22M19 15H22M10 9L15 12L10 15Z");
    auto *fft = sim->addAction(UiScale::bilingual("PULSE vs. SCERPA 4…", "PULSE 与 SCERPA 4 对比…"), this,
                               [this] { showMolecularComparison(this); });
    fft->setObjectName("molecularFftComparison");
    fft->setIconText(UiScale::bilingual("PULSE vs. SCERPA 4", "PULSE 与 SCERPA 4 对比"));
    fft->setToolTip(UiScale::bilingual("Compare PULSE with original SCERPA 4.",
                             "用相同版图和输入对比 PULSE 与原版 SCERPA 4。"));
    WorkbenchIcons::line(fft, "M3 4V20H21M5 14H8L10 7L14 17L16 10L18 14H21");
    const auto fftReport = qEnvironmentVariable("IFCN_FFT_REPORT");
    if (!fftReport.isEmpty() && !qApp->property("fftReportShown").toBool()) {
        qApp->setProperty("fftReportShown", true);
        QTimer::singleShot(0, this, [this, fftReport] { showMolecularComparison(this, fftReport); });
    }
    sim->addAction(tr("Edit Input Vectors…"), this, &MolecularEditor::simulationSetup, QKeySequence("Ctrl+F"));
    lastWave = sim->addAction(tr("Last Waveform"), this, [this] { openWaveform(resultPath); });
    lastWave->setEnabled(false);
    auto *recent = sim->addMenu(tr("Recent Waveforms"));
    connect(recent, &QMenu::aboutToShow, this, [recent] { WaveformWindow::populateRecentFiles(recent); });
    auto *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("Research Timeline"), this, [this] { AlgorithmReferencesDialog(this).exec(); });
    help->addAction(tr("Contact Us"), this, [this] { ContactUsDialog(this).exec(); });
    help->addAction(tr("Check for Updates…"), this, [this] { UpdateDialog::check(this); });

    auto *bar = addToolBar(tr("Molecular Design"));
    bar->setMovable(false);
    bar->setIconSize(QSize(21, 21));
    bar->addActions({undo, redo});
    bar->addSeparator();
    auto *modes = new QActionGroup(this);
    selectTool = modes->addAction(tr("Select"));
    selectTool->setCheckable(true);
    selectTool->setToolTip(tr("Select or move a cell. Drag empty space to pan. Esc exits placement."));
    connect(selectTool, &QAction::triggered, this, [this] { canvas->setTool({}); });
    placeTool = modes->addAction(tr("Place"));
    placeTool->setCheckable(true);
    placeTool->setToolTip(tr("Place the selected template. Use R to change orientation."));
    connect(placeTool, &QAction::triggered, this,
            [this] { canvas->setTool(orientations->currentData().toString()); });
    bar->addActions({selectTool, placeTool, grid});
    bar->addSeparator();
    auto *nand = tools->addAction(UiScale::bilingual("SCERPA · Two-stage NAND comparison…", "SCERPA · 两级 NAND 对照实验…"),
                                  this, [this] { runFabricNand(this); });
    nand->setObjectName("fabricNandDemo");
    const QString report = qEnvironmentVariable("IFCN_NAND_REPORT");
    if (!report.isEmpty() && !qApp->property("fabricNandShown").toBool()) {
        qApp->setProperty("fabricNandShown", true);
        QTimer::singleShot(0, this, [this, report] { openFabricNandReport(this, report); });
    }
    bar->addAction(route);
    bar->widgetForAction(route)->setObjectName("primaryAlgorithmButton");
    bar->addAction(adaptive);
    if (auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(adaptive)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar->addAction(fft);
    if (auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(fft)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar->addSeparator();
    bar->addActions({smaller, fit, larger});
    bar->setObjectName("molecularToolbar");
}

void MolecularEditor::chooseFamily(int index)
{
    if (index < 0)
        return;
    orientations->clear();
    const auto kind = families->item(index)->data(Qt::UserRole).toString();
    for (const auto &tile : mol::library())
        if (category(tile) == kind)
            orientations->addItem(MolecularCanvas::preview(tile), tile.inputs + " → " + tile.outputs, tile.id);
    placeTool->trigger();
}

void MolecularEditor::showStatus(const QString &text)
{
    status->setToolTip(text);
    status->setText(status->fontMetrics().elidedText(text, Qt::ElideMiddle, qMax(110, width() - 110)));
}

void MolecularEditor::reportError(const QString &text)
{
    showStatus(text.section('\n', 0, 0));
    if (qEnvironmentVariableIntValue("IFCN_NONINTERACTIVE"))
        qWarning("%s", qPrintable(text));
    else
        QMessageBox::warning(this, tr("Molecular Design"), text);
}

void MolecularEditor::showRules()
{
    const auto error = issueDetails(rules.errors);
    if (!error.isEmpty())
        return reportError(error);
    QMessageBox::information(
        this, tr("Check Design"),
        state.design.tiles.isEmpty()
            ? tr("Paired ports and geometry are valid. Set each output delay manually before simulation.")
            : tr("The SIM(7) templates, paired ports, phase 3 → 0 connections and synchronous arrivals "
                 "passed."));
}

void MolecularEditor::refresh()
{
    const bool empty = state.design.sites.isEmpty();
    const bool raw = !empty && state.design.tiles.isEmpty();
    if (raw)
        selectTool->trigger();
    placeTool->setEnabled(!raw);
    families->setEnabled(!raw);
    orientations->setEnabled(!raw);
    refreshInspector();
    showStatus(raw                      ? tr("Imported geometry · template editing unavailable")
               : empty                  ? tr("SIM(7) · Choose a cell to start")
               : rules.errors.isEmpty() ? tr("Four phases · Double-click a port to rename it")
                                        : issueText(rules.errors.first()));
}

void MolecularEditor::refreshInspector()
{
    int active = 0;
    for (const auto &s : state.design.sites)
        active += s.role == mol::Role::Active;
    metrics->setText(tr("%1 tiles  ·  %2 active molecules\n%3 input vectors  ·  DB17")
                         .arg(state.design.tiles.size())
                         .arg(2 * active)
                         .arg(state.sim.words.size()));
    const auto names = rules.inputs + rules.outputs;
    pins->setRowCount(names.size());
    for (int row = 0; row < names.size(); ++row) {
        const bool in = row < rules.inputs.size();
        auto cycles = in ? QStringLiteral("0") : QStringLiteral("—");
        if (!in && state.sim.latency.contains(names[row]))
            cycles = QString::number(state.sim.latency[names[row]]);
        const QStringList items{names[row], in ? tr("Input") : tr("Output"), cycles};
        for (int col = 0; col < 3; ++col) {
            auto *item = pins->item(row, col);
            if (!item) {
                item = new QTableWidgetItem;
                pins->setItem(row, col, item);
            }
            item->setText(items[col]);
            item->setToolTip(items[col] + "\n" + tr("Double-click to rename"));
        }
    }
    ruleSummary->setText(state.design.sites.isEmpty() ? tr("No cells placed")
                         : !rules.errors.isEmpty()    ? tr("%1 design issues").arg(rules.errors.size())
                         : state.design.tiles.isEmpty() ? tr("Geometry only")
                                                       : tr("Design checks passed"));
    ruleSummary->setToolTip(issueDetails(rules.errors));
}

void MolecularEditor::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    setFont(UiScale::uiFont(UiScale::workspacePercent(e->size())));
    if (inspectorAction && (e->oldSize().isEmpty() || (e->oldSize().width() < 720) != (width() < 720)))
        PreferencesDialog::fitInspector(inspectorAction, width() >= 720);
    if (auto *bar = findChild<QToolBar *>("molecularToolbar")) {
        const int size = UiScale::px(width() < 800 ? 16 : 21, UiScale::workspacePercent(e->size()));
        bar->setIconSize(QSize(size, size));
    }
    if (families) {
        int size = qBound(14, (height() - 240) / 7 - 12, UiScale::px(36));
        families->setIconSize(QSize(size, size));
        families->setSpacing(height() < 560 ? 0 : 2);
    }
    if (status)
        showStatus(status->toolTip());
}
