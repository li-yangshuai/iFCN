#include "ui/mainwindow/DesignFile.h"
#include "MolecularEditor.h"
#include "MolecularCanvas.h"
#include "MolecularComparison.h"
#include "FabricRouteView.h"
#include "FabricVoltageDialog.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/WorkbenchIcons.h"
#include "ui/widgets/AlgorithmReferencesDialog.h"
#include "ui/widgets/ContactUsDialog.h"
#include "ui/widgets/PreferencesDialog.h"
#include "ui/widgets/PreviewSelector.h"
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
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace
{
constexpr auto t = UiScale::bilingual;

QVector<mol::Site> brushFor(int row, QChar side)
{
    if (row >= 0 && row < 4)
        return {{{}, mol::Role::Active, row, {}, 0}};
    if (row == 4 || row == 5)
        return {{{}, mol::Role::Constant, 0, row == 4 ? "C0" : "C1", side == 'E' ? 180 : 0}};
    if (row == 6 || row == 7)
        return mol::portPair(row == 6 ? mol::Role::Input : mol::Role::Output, side, {});
    return {};
}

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

int libraryIconSize(QSize workspace, int rows)
{
    // Reserve room for the headings, direction controls and row padding.
    const int scale = UiScale::workspacePercent(workspace);
    const int available = workspace.height() - UiScale::px(240, qMax(100, scale));
    return qBound(14, available / qMax(1, rows) - 16, UiScale::px(36));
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
    connect(canvas, &MolecularCanvas::cellPlaced, this, &MolecularEditor::placeCell);
    connect(canvas, &MolecularCanvas::deleteRequested, this, &MolecularEditor::removeSelected);
    connect(canvas, &MolecularCanvas::selectionChanged, this,
            [this](int index) { remove->setEnabled(index >= 0); });
    connect(canvas, &MolecularCanvas::selectRequested, selectTool, &QAction::trigger);
    connect(canvas, &MolecularCanvas::zoomChanged, this,
            [this](int value) { zoom->setText(value > 0 ? QString::number(value) + "%" : "<1%"); });
    connect(families, &QListWidget::currentRowChanged, this, &MolecularEditor::chooseFamily);
    connect(families, &QListWidget::itemClicked, this, [this] { placeTool->trigger(); });
    connect(orientations, QOverload<int>::of(&QComboBox::activated), this, [this] { placeTool->trigger(); });
    connect(libraryTabs, &QTabWidget::currentChanged, this, [this] {
        canvas->setCellMode(libraryTabs->currentWidget() == cellPage);
        placeTool->trigger();
        refresh();
    });
    connect(cellTypes, &QListWidget::currentRowChanged, this, &MolecularEditor::chooseCell);
    connect(cellTypes, &QListWidget::itemClicked, this, [this] { placeTool->trigger(); });
    connect(cellSide, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        if (canvas->cellMode())
            placeTool->trigger();
    });
    connect(pins, &QTableWidget::cellDoubleClicked, this, &MolecularEditor::renamePin);
    families->setCurrentRow(0);
    cellTypes->setCurrentRow(0);
    selectTool->trigger();
    UiScale::installZoomShortcuts(this);
    UiScale::onChanged(this, [this] {
        families->setIconSize(QSize(1, 1) * libraryIconSize(size(), families->count()));
        updateWorkspaceFont();
    });
    UiScale::onLanguageChanged(this, [this] {
        updateWorkspaceFont();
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
    libraryTabs = new QTabWidget;
    libraryTabs->setObjectName("molecularLibraryTabs");
    libraryTabs->setMinimumWidth(118);
    libraryTabs->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    libraryTabs->setDocumentMode(true);
    libraryTabs->setUsesScrollButtons(false);
    libraryTabs->tabBar()->setExpanding(true);
    libraryTabs->setStyleSheet("QTabBar::tab { padding: 5px 1px; }");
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
    orientations->setMinimumContentsLength(7); // e.g. NWS → E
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
    buildCellPage();
    libraryTabs->addTab(left, t("Tiles", "模块"));
    libraryTabs->setCurrentWidget(left); // Keep the SIM(7) library selected on a new document.
    splitter->addWidget(libraryTabs);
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
    connect(splitter, &QSplitter::splitterMoved, this, [this](int, int handle) {
        if (handle == 1)
            preferredLibraryWidth = libraryTabs->width();
        else if (handle == 2)
            preferredInspectorWidth = splitter->widget(2)->width();
    });
    status = new QLabel;
    status->setObjectName("molecularStatus");
    status->setTextFormat(Qt::PlainText);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusBar()->addWidget(status, 1);
    statusBar()->setSizeGripEnabled(false);
    zoom = new QLabel("100%");
    zoom->setObjectName("molecularZoom");
    statusBar()->addPermanentWidget(zoom);
}

void MolecularEditor::buildCellPage()
{
    cellPage = new QWidget;
    auto *layout = new QVBoxLayout(cellPage);
    layout->setContentsMargins(7, 4, 7, 8);
    layout->addWidget(heading(t("DB17 cells", "DB17 元胞")));
    cellTypes = new QListWidget;
    cellTypes->setObjectName("molecularCells");
    cellTypes->setSpacing(2);
    cellTypes->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    cellTypes->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    cellTypes->setStyleSheet("QListWidget::item { padding: 4px; }");
    const QStringList labels{t("Phase 0", "相位 0"), t("Phase 1", "相位 1"), t("Phase 2", "相位 2"),
                             t("Phase 3", "相位 3"), "C0", "C1", tr("Input"), tr("Output")};
    for (int row = 0; row < labels.size(); ++row) {
        auto *item = new QListWidgetItem(MolecularCanvas::cellIcon(brushFor(row, 'W')), labels[row], cellTypes);
        item->setToolTip(row < 4 ? t("Click an empty site to place a cell or an active cell to change its phase.",
                                       "单击空位放置元胞，单击已有的有源元胞更改相位。")
                         : row < 6 ? t("Place a constant driver or change an existing constant.",
                                       "放置常量驱动元胞或更改已有常量。")
                         : row == 6 ? t("Place a pair of input pins next to two phase-0 cells.",
                                        "在两个相位 0 元胞旁放置一对输入端口。")
                                    : t("Place paired outputs next to phase 3. For PULSE, choose W or E.",
                                        "在相位 3 元胞旁放置一对输出端口。使用 PULSE 时请选择 W 或 E。"));
    }
    layout->addWidget(cellTypes, 1);
    sideTitle = heading(t("Terminal side", "端口位置"));
    layout->addWidget(sideTitle);
    cellSide = new QComboBox;
    cellSide->setObjectName("molecularCellSide");
    cellSide->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    cellSide->setMinimumContentsLength(4);
    cellSide->setToolTip(t("Choose the side of the circuit where the pins are placed.",
                            "选择端口所在的电路边缘。"));
    layout->addWidget(cellSide);
    auto *hint = new QLabel(t("Esc select · Del erase", "Esc 选择 · Del 删除"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    libraryTabs->addTab(cellPage, t("Cells", "元胞"));
}

void MolecularEditor::chooseCell(int index)
{
    const QSignalBlocker blocked(cellSide);
    cellSide->clear();
    sideTitle->setVisible(index >= 4);
    cellSide->setVisible(index >= 4);
    if (index >= 4) {
        sideTitle->setText(index < 6 ? t("Driver side", "驱动位置") : t("Terminal side", "端口位置"));
        cellSide->addItem(t("W · Left", "W · 左"), "W");
        cellSide->addItem(t("E · Right", "E · 右"), "E");
        if (index >= 6) {
            cellSide->addItem(t("N · Top", "N · 上"), "N");
            cellSide->addItem(t("S · Bottom", "S · 下"), "S");
        }
        if (index == 7) {
            const auto hint = t("For top or bottom outputs, use Molecular Simulation (F5).",
                                "上下方向的输出请使用分子仿真（F5）。");
            cellSide->setItemData(2, hint, Qt::ToolTipRole);
            cellSide->setItemData(3, hint, Qt::ToolTipRole);
            cellSide->setCurrentIndex(1);
        }
    }
    if (canvas->cellMode())
        placeTool->trigger();
}

QVector<mol::Site> MolecularEditor::cellBrush() const
{
    const auto side = cellSide->currentData().toString();
    return brushFor(cellTypes->currentRow(), side.isEmpty() ? QChar('W') : side.at(0));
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
    auto *array = create->addAction(tr("MolFCN · 32-lane FPGA"), this, [this] { host->openArray32Tab(); });
    array->setObjectName("newArray32");
    array->setIconText(tr("FPGA Array"));
    array->setToolTip(tr("Open the 32-lane FPGA array in a new tab to edit LUTs and routing."));
    WorkbenchIcons::line(array, "M3 3h6v6H3zM15 3h6v6h-6zM3 15h6v6H3zM15 15h6v6h-6z"
                                "M9 6h6M9 18h6M6 9v6M18 9v6");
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
    file->addAction(tr("Molecular Models…"), this, [this] { configureModels(this, ModelUse::Preferences); });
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
    connect(new PreviewSelector(tabs, view), &PreviewSelector::modeSelected, canvas, &MolecularCanvas::setPreviewMode);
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
    route->setIconText(t("Direct P&&R…", "独立电路布线…"));
    route->setToolTip(tr("Route a combinational Verilog design or SIM(7) reference circuit."));
    tools->addAction(tr("Check Design"), this, &MolecularEditor::showRules);
    auto *sim = menuBar()->addMenu(tr("&Simulation"));
    sim->addAction(tr("Digital Verification…"), this, &MolecularEditor::verifyLogic)
        ->setObjectName("molecularVerification");
    sim->addAction(tr("Molecular Simulation…"), this, &MolecularEditor::simulationSetup, Qt::Key_F5)
        ->setObjectName("molecularSimulation");
    auto *adaptive = sim->addAction(UiScale::bilingual("PULSE Simulation…", "PULSE 仿真…"),
                                    this, [this] { showMolecularComparison(this); });
    adaptive->setObjectName("molecularAdaptiveSimulation");
    adaptive->setIconText("PULSE");
    adaptive->setToolTip(UiScale::bilingual(
        "Run PULSE on the current DB17 design or select a preset to compare with SCERPA 4.",
        "使用 PULSE 仿真当前 DB17 电路，或选择预设电路与 SCERPA 4 对比。"));
    WorkbenchIcons::line(adaptive, "M5 5H19V19H5ZM9 2V5M15 2V5M9 19V22M15 19V22"
                                   "M2 9H5M2 15H5M19 9H22M19 15H22M10 9L15 12L10 15Z");
    const auto fftReport = qEnvironmentVariable("IFCN_FFT_REPORT");
    if (!fftReport.isEmpty() && !qApp->property("fftReportShown").toBool()) {
        qApp->setProperty("fftReportShown", true);
        QTimer::singleShot(0, this, [this, fftReport] { showMolecularComparison(this, fftReport); });
    }
    sim->addAction(tr("Edit Input Vectors…"), this, &MolecularEditor::simulationSetup, QKeySequence("Ctrl+F"));
    lastWave = sim->addAction(tr("Last Waveform"), this, [this] { openWaveform(resultPath); });
    lastWave->setObjectName("molecularLastWave");
    lastWave->setEnabled(false);
    auto *recent = sim->addMenu(tr("Recent Waveforms"));
    connect(recent, &QMenu::aboutToShow, this, [recent] { WaveformWindow::populateRecentFiles(recent); });
    auto *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("Research Timeline"), this, [this] {
        AlgorithmReferencesDialog(this, AlgorithmReferencesDialog::Track::Molecular).exec();
    })->setObjectName("algorithmReferences");
    help->addAction(tr("Contact Us"), this, [this] { ContactUsDialog(this).exec(); });
    help->addAction(tr("Check for Updates…"), this, [this] { UpdateDialog::check(this); });

    auto *bar = addToolBar(tr("Molecular Design"));
    bar->setMovable(false);
    bar->setIconSize(QSize(21, 21));
    bar->addActions({undo, redo});
    setupChat(tools, bar, inspectorAction, 720, {undo, redo, remove}, splitter->widget(0));
    bar->addSeparator();
    auto *modes = new QActionGroup(this);
    selectTool = modes->addAction(tr("Select"));
    selectTool->setCheckable(true);
    selectTool->setToolTip(tr("Select or move a cell. Drag empty space to pan. Esc exits placement."));
    connect(selectTool, &QAction::triggered, this, [this] { canvas->setTool({}); });
    // Picking a brush leaves keyboard focus in the palette. Escape must
    // cancel placement there too, before a click can repaint the circuit.
    auto *cancel = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    cancel->setContext(Qt::WidgetWithChildrenShortcut);
    connect(cancel, &QShortcut::activated, this, [this] {
        selectTool->trigger();
        canvas->select(-1);
    });
    placeTool = modes->addAction(tr("Place"));
    placeTool->setCheckable(true);
    placeTool->setToolTip(t("Place the selected template or DB17 cell.", "放置所选模板或 DB17 元胞。"));
    connect(placeTool, &QAction::triggered, this, [this] {
        if (canvas->cellMode())
            canvas->setCellTool(cellBrush());
        else
            canvas->setTool(orientations->currentData().toString());
    });
    bar->addActions({selectTool, placeTool, grid});
    bar->addSeparator();
    auto *nand = tools->addAction(t("SCERPA · Two-stage NAND comparison…", "SCERPA · 两级 NAND 对照实验…"),
                                  this, [this] { runFabricNand(this); });
    nand->setObjectName("fabricNandDemo");
    const QString report = qEnvironmentVariable("IFCN_NAND_REPORT");
    if (!report.isEmpty() && !qApp->property("fabricNandShown").toBool()) {
        qApp->setProperty("fabricNandShown", true);
        QTimer::singleShot(0, this, [this, report] { openFabricNandReport(this, report); });
    }
    const auto fabricProblem = fabricRouteUnavailableReason();
    const bool canRoute = fabricProblem.isEmpty();
    const auto unavailable = t("16-lane FPGA · Setup required", "16 路 FPGA · 需要配置");
    auto *fabric = tools->addAction(canRoute ? fabricRouteLabel() : unavailable,
                                    this, [this] { showFabricRoutes(this); });
    fabric->setObjectName("fabricRoutes");
    fabric->setEnabled(canRoute);
    fabric->setToolTip(canRoute ? fabricRouteTip() : fabricProblem);
    tools->setToolTipsVisible(true);
    WorkbenchIcons::line(fabric, "M3 4h5v5H3zM16 15h5v5h-5zM8 6h5v11h3M3 18h5v-5h4M16 6h5");
    auto *primary = canRoute ? fabric : array;
    bar->addAction(primary);
    auto *fabricButton = qobject_cast<QToolButton *>(bar->widgetForAction(primary));
    fabricButton->setObjectName("fabricRouteButton");
    fabricButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    auto *fabricMenu = new QMenu(fabricButton);
    fabricMenu->setToolTipsVisible(true);
    if (canRoute)
        fabricMenu->addAction(fabric->icon(), t("Map a circuit to 16 lanes × 3 rows…", "映射电路到 16 通道 × 3 行阵列…"),
                              fabric, &QAction::trigger);
    else
        fabricMenu->addAction(fabric);
    fabricMenu->addAction(array->icon(), t("Edit the 32-lane array…", "编辑 32 路阵列…"),
                          array, &QAction::trigger)->setObjectName("openFpgaArray");
    fabricButton->setMenu(fabricMenu);
    fabricButton->setPopupMode(QToolButton::MenuButtonPopup);
    fabricButton->setStyleSheet(
        "QToolButton#fabricRouteButton { padding: 2px 20px 2px 5px; }"
        "QToolButton#fabricRouteButton::menu-button { width: 16px; background: transparent; border: none; }"
        "QToolButton#fabricRouteButton::menu-arrow { image: url(:/chevron-down.svg); width: 10px; height: 7px; }");
    if (canRoute && qEnvironmentVariableIntValue("IFCN_FABRIC_AUTOSHOW") && !qApp->property("fabricAutoShown").toBool()) {
        qApp->setProperty("fabricAutoShown", true);
        QTimer::singleShot(0, fabric, &QAction::trigger);
    }
    bar->addAction(adaptive);
    if (auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(adaptive)))
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    bar->addAction(route);
    bar->widgetForAction(route)->setObjectName("primaryAlgorithmButton");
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
    refreshInspector();
    showStatus(raw && !canvas->cellMode()
                   ? t("Custom layout · Place a template with its ports or switch to Cells to edit individual sites.",
                       "自定义版图 · 可放置带端口的模板，或切换至“元胞”逐格编辑。")
               : raw && rules.errors.isEmpty() && state.sim.latency.size() != rules.outputs.size()
                   ? t("Custom layout · Press F5 to set the output delays before simulation.",
                       "自定义版图 · 请先按 F5 设置各输出延迟，再运行仿真。")
               : empty && canvas->cellMode()
                   ? t("DB17 · Click to place a cell. Click an active cell to change its phase.",
                       "DB17 · 单击空位放置元胞，单击有源元胞更改相位。")
               : empty                  ? tr("SIM(7) · Choose a cell to start")
               : rules.errors.isEmpty() ? tr("Four phases · Double-click a port to rename it")
                                        : issueText(rules.errors.first()));
}

void MolecularEditor::refreshInspector()
{
    int active = 0;
    for (const auto &s : state.design.sites)
        active += s.role == mol::Role::Active;
    const bool raw = state.design.tiles.isEmpty();
    const auto format = raw ? t("Active cells  %1\nActive molecules  %2\nInput vectors  %3  ·  DB17",
                                "%1 个有源元胞  ·  %2 个有源分子\n%3 组输入向量  ·  DB17")
                            : t("Tiles  %1\nActive molecules  %2\nInput vectors  %3  ·  DB17",
                                "%1 个模块  ·  %2 个有源分子\n%3 组输入向量  ·  DB17");
    metrics->setText(format.arg(raw ? active : state.design.tiles.size())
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
                         : !raw ? tr("Design checks passed")
                         : state.sim.latency.size() == rules.outputs.size()
                             ? t("Manual delays set", "手动延迟已设置")
                             : t("Custom cells · Set delays (F5)", "自定义元胞 · 设置输出延迟（F5）"));
    ruleSummary->setToolTip(issueDetails(rules.errors));
}

void MolecularEditor::updateWorkspaceFont()
{
    const auto scale = UiScale::workspacePercent(size());
    const auto text = UiScale::workspaceFont(scale);
    const auto library = UiScale::libraryFont(scale);
    const auto statusText = UiScale::statusFont(scale);
    const auto *tilePage = families->parentWidget();
    setFont(text);
    canvas->setFont(UiScale::uiFont(scale));
    // Stylesheets can block font inheritance on individual controls.
    for (auto *widget : findChildren<QWidget *>()) {
        if (qobject_cast<QMenu *>(widget) && widget->parentWidget() &&
            widget->parentWidget()->window() == window())
            widget->setFont(text);
        else if (widget == status || widget == zoom)
            widget->setFont(statusText);
        else if (widget->window() == window() &&
                 (qobject_cast<QAbstractButton *>(widget) || qobject_cast<QLabel *>(widget) ||
                  qobject_cast<QAbstractItemView *>(widget) || qobject_cast<QComboBox *>(widget) ||
                  qobject_cast<QTabBar *>(widget)))
            widget->setFont(tilePage->isAncestorOf(widget) ? library : text);
    }
    // Combo box popups live in separate windows.
    orientations->view()->setFont(library);
    cellSide->view()->setFont(text);

    // Let the splitter reclaim space on a small screen. These are preferred
    // widths, so changing the font never raises the minimum window size.
    const int list = families->sizeHintForColumn(0) + 2 * families->spacing() +
                     families->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, families);
    const auto margins = tilePage->layout()->contentsMargins();
    const int tiles = qMax(tilePage->minimumSizeHint().width(), list + margins.left() + margins.right());
    const int left = qMax(tiles, preferredLibraryWidth ? preferredLibraryWidth : UiScale::px(162, scale));
    // All three columns stretch equally. Leave enough space for the longest header.
    auto *header = pins->horizontalHeader();
    int column = 0;
    for (int i = 0; i < header->count(); ++i)
        column = qMax(column, header->sectionSizeHint(i));
    const auto padding = pins->parentWidget()->layout()->contentsMargins();
    const int inspector = column * header->count() + padding.left() + padding.right();
    const int right = qMax(inspector, preferredInspectorWidth ? preferredInspectorWidth : UiScale::px(225, scale));
    splitter->setSizes({left, canvas->minimumWidth(), right});
}

void MolecularEditor::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    if (e->oldSize().isEmpty() || UiScale::workspacePercent(e->size()) != UiScale::workspacePercent(e->oldSize()))
        updateWorkspaceFont();
    if (auto *bar = findChild<QToolBar *>("molecularToolbar")) {
        const int size = UiScale::px(width() < 800 ? 16 : 21, UiScale::workspacePercent(e->size()));
        bar->setIconSize(QSize(size, size));
        if (auto *fpga = bar->findChild<QToolButton *>("fabricRouteButton"))
            fpga->setToolButtonStyle(width() < 800 ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    }
    if (families) {
        int size = qBound(14, (height() - 240) / 7 - 12, UiScale::px(36));
        families->setIconSize(QSize(1, 1) * libraryIconSize(e->size(), families->count()));
        families->setSpacing(height() < 560 ? 0 : 2);
        cellTypes->setIconSize(QSize(1, 1) * qMin(size, UiScale::px(25)));
        cellTypes->setSpacing(families->spacing());
    }
    if (status)
        showStatus(status->toolTip());
}
