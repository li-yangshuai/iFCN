#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/items/QCAPalette.h"
#include "ui/widgets/AlgorithmReferencesDialog.h"
#include "ui/widgets/ContactUsDialog.h"
#include "ui/widgets/UpdateDialog.h"
#include "ui/widgets/LayoutDialog.h"
#include "ui/widgets/PreviewSelector.h"
#include "ui/widgets/SimulationSettingsDialog.h"
#include <QMenuBar>
#include <QDockWidget>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QKeySequence>
#include <QPlainTextEdit>
#include <QSizePolicy>
#include <QToolButton>

namespace {
QWidget *createToolbarSpacer(QWidget *parent)
{
    auto *spacer = new QWidget(parent);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    spacer->setStyleSheet(QStringLiteral("background: transparent;"));
    return spacer;
}

} // namespace

void MainWindow::inputVectors(QAction *engine)
{
    // The menu and editor run against the same circuit and vector snapshots.
    // Never create a temporary circuit while waiting for the first vector.
    refreshInputNames();
    const bool firstUse = !vectorEditor;
    if (firstUse) {
        vectorEditor = new Typewindow(this, inputname);
        connect(vectorEditor, &Typewindow::settingsRequested, simulationSettingsAction, &QAction::trigger);
        connect(vectorEditor, &Typewindow::runRequested, this, [this](bool coherence) {
            auto *action = coherence ? startCoherenceSimWithSelectiveAction : starBistableSimWithSelectiveAction;
            if (action->isEnabled()) action->trigger();
        });
        connect(this, &MainWindow::savedinputname, vectorEditor, &Typewindow::setInputs);
    }
    vectorEditor->setDesignName(QFileInfo(currentFilePath()).fileName());
    vectorEditor->setBusy(!starBistableSimWithSelectiveAction->isEnabled());
    const bool coherence = engine == startCoherenceSimWithSelectiveAction;
    if (engine) vectorEditor->setCoherence(coherence);
    if (!engine || firstUse || vectorEditor->needsReview() || !vectorEditor->canRun()) {
        if (vectorEditor->isMinimized()) vectorEditor->showNormal();
        vectorEditor->show();
        vectorEditor->raise();
        vectorEditor->activateWindow();
        return;
    }
    if (prepareSimulationInput(engine))
        simulationManager->runSelectiveSimulation(vectorEditor->snapshot(), coherence);
}

bool MainWindow::prepareSimulationInput(QAction *engine)
{
    if (!currentSceneCellCount()) {
        onSimulationFailed(tr("Place QCA cells or map a layout before starting a simulation."));
        return false;
    }
    QString sourceFileName;
    const QString snapshotFileName = createAnalysisSnapshot(sourceFileName);
    if (snapshotFileName.isEmpty()) return false;
    const QFileInfo sourceInfo(sourceFileName);
    const QString resultBasePath = sourceInfo.dir().filePath(sourceInfo.completeBaseName());
    if (!simulationManager->setSimulationInputFile(
                snapshotFileName, resultBasePath, snapshotFileName)) {
        QFile::remove(snapshotFileName);
        return false;
    }

    simulationEngine = engine;
    printToStatusBar(tr("Simulation input snapshot generated from the current canvas."));
    return true;
}

void MainWindow::createActions()
{

    /******** "新建"动作 *********/
    newAction = new QAction(QIcon(QDir::toNativeSeparators(":/new.png")), tr("&New"), this);
    //newAction->setShortcuts(tr("Ctrl+N"));
    newAction->setShortcuts(QKeySequence::New);
    newAction->setStatusTip(tr("Start a new design in a separate tab"));
    connect(newAction, SIGNAL(triggered()), this, SLOT( slotNew() ));

    /******** "打开"动作 *********/
    openAction = new QAction(QIcon(QDir::toNativeSeparators(":/open.png")), tr("&Open"), this);
    //openAction->setShortcuts(tr("Ctrl+O"));
    openAction->setShortcuts(QKeySequence::Open);
    openAction->setStatusTip(tr("Open a QCA or molecular design, or a Verilog source file."));
    connect(openAction, &QAction::triggered, this, &MainWindow::slotOpen);

    /******** "保存"动作 *********/
    saveAction = new QAction(QIcon(QDir::toNativeSeparators(":/save.png")), tr("&Save"), this);
    saveAction->setShortcuts(QKeySequence::Save);
    saveAction->setStatusTip(tr("Save the current layout or edited Verilog source"));
    connect(saveAction, &QAction::triggered, this, &MainWindow::slotSave);
    connect(verilogSourceEditor, &QPlainTextEdit::modificationChanged, this, &MainWindow::updateUi);
    verilogSourceEditor->addAction(saveAction);

    /******** "另存为"动作 *********/
    saveAsAction = new QAction(QIcon(QDir::toNativeSeparators(":/save.png")), tr("Save &As…"), this);
    saveAsAction->setShortcuts(QKeySequence::SaveAs);
    saveAsAction->setStatusTip(tr("Save the current design under a new name"));
    connect(saveAsAction, &QAction::triggered, this, &MainWindow::slotSaveAs);

    for (auto *action : {newAction, openAction, saveAction, saveAsAction}) {
        const auto key = action->shortcut().toString(QKeySequence::NativeText);
        action->setToolTip(key.isEmpty() ? action->statusTip() : action->statusTip() + " (" + key + ")");
    }
    createEditActions();

    toggleCellGridAction = new QAction(tr("Grid"), this);
    toggleCellGridAction->setObjectName("cellGrid");
    toggleCellGridAction->setCheckable(true);
    toggleCellGridAction->setToolTip(tr("Show or hide cell grid lines"));
    toggleCellGridAction->setStatusTip(toggleCellGridAction->toolTip());
    connect(toggleCellGridAction, &QAction::toggled, view, &QCADView::setCellGridVisible);

    toggleClockGridAction = new QAction(tr("Clock Zones"), this);
    toggleClockGridAction->setObjectName("clockZones");
    toggleClockGridAction->setCheckable(true);
    toggleClockGridAction->setChecked(true);
    toggleClockGridAction->setToolTip(tr("Show or hide clock zones"));
    toggleClockGridAction->setStatusTip(toggleClockGridAction->toolTip());
    connect(toggleClockGridAction, &QAction::toggled, this, &MainWindow::slotToggleClockGrid);

    /******** "高清视图"动作 *********/
    toggleHighQualityViewAction = new QAction(tr("High-Quality Rendering"), this);
    toggleHighQualityViewAction->setObjectName(QStringLiteral("highQualityView"));
    toggleHighQualityViewAction->setCheckable(true);
    toggleHighQualityViewAction->setChecked(false);
    toggleHighQualityViewAction->setStatusTip(tr("Smooth edges and show more cell detail when zoomed out"));
    connect(toggleHighQualityViewAction, &QAction::toggled, this, &MainWindow::slotToggleHighQualityView);

    /******** "状态栏视图"动作 *********/
    toggleStatusBarAction = new QAction(tr("Show Status Bar"), this);
    toggleStatusBarAction->setCheckable(true);
    toggleStatusBarAction->setChecked(true);  // 默认不勾选（状态栏隐藏）
    connect(toggleStatusBarAction, &QAction::toggled, this, &MainWindow::toggleStatusBar);

    /******** "全屏截图"动作 *********/
    captureFullScreen = new QAction(QIcon(QDir::toNativeSeparators(":/camera.png")), tr("Save Workspace Screenshot…"), this);
    captureFullScreen->setObjectName(QStringLiteral("saveWorkspaceScreenshot"));
    captureFullScreen->setStatusTip(tr("Save an image of the current design workspace"));
    captureFullScreen->setShortcut(tr("Ctrl+P"));
    connect(captureFullScreen, &QAction::triggered, this, &MainWindow::slotCaptureFullWindow);

    /******** "仿真"动作 *********/
    connect(simulationManager, &SimulationManager::simulationFinished,
            this, &MainWindow::onSimulationFinished);
    connect(simulationManager, &SimulationManager::simulationFailed,
            this, &MainWindow::onSimulationFailed);
    connect(this, &MainWindow::savedname, simulationManager, &SimulationManager::slotSavedname);//for 仿真文件名
    connect(simulationManager, &SimulationManager::energyAnalysisFinished,
            this, &MainWindow::onEnergyAnalysisFinished);
    connect(simulationManager, &SimulationManager::energyAnalysisFailed,
            this, &MainWindow::onEnergyAnalysisFailed);
    connect(simulationManager, &SimulationManager::operationStarted,
            customStatusBar, &CustomStatusBar::startOperation);
    connect(simulationManager, &SimulationManager::operationStarted, this,
            [this](const QString &title) {
                analysisForCurrentDesign = true;
                analysisSnapshotStale = false;
                analysisTitle = title;
                setAnalysisBusy(true);
            });
    connect(simulationManager, &SimulationManager::operationFinished, this, [this] { setAnalysisBusy(false); });
    connect(simulationManager, &SimulationManager::operationFailed, this, [this] { setAnalysisBusy(false); });
    connect(simulationManager, &SimulationManager::operationProgress,
            customStatusBar, &CustomStatusBar::updateOperation);
    connect(simulationManager, &SimulationManager::operationFinished,
            customStatusBar, &CustomStatusBar::finishOperation);
    connect(simulationManager, &SimulationManager::operationFailed,
            customStatusBar, &CustomStatusBar::failOperation);
    connect(verilogHandler, &VerilogHandler::operationStarted,
            customStatusBar, &CustomStatusBar::startOperation);
    connect(verilogHandler, &VerilogHandler::operationProgress,
            customStatusBar, &CustomStatusBar::updateOperation);
    connect(verilogHandler, &VerilogHandler::operationFinished,
            customStatusBar, &CustomStatusBar::finishOperation);
    connect(verilogHandler, &VerilogHandler::operationFailed,
            customStatusBar, &CustomStatusBar::failOperation);

    simulationSettingsAction = new QAction(tr("Simulation Settings…"), this);
    simulationSettingsAction->setObjectName("simulationSettings");
    connect(simulationSettingsAction, &QAction::triggered, this, [this] {
        QWidget *owner = vectorEditor && vectorEditor->isActiveWindow() ? static_cast<QWidget *>(vectorEditor.data()) : this;
        SimulationSettingsDialog dialog(simulationManager->simulationSettings(), owner);
        if (dialog.exec() == QDialog::Accepted)
            simulationManager->setSimulationSettings(dialog.settings());
    });
    startBistableSimAction = new QAction(tr("&Start Bistable Simulation"), this);
    startBistableSimAction->setShortcut(tr("Ctrl+B"));
    startBistableSimAction->setStatusTip(tr("Start Bistable Simulation"));
    connect(startBistableSimAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput(startBistableSimAction)) {
            simulationManager->slotBistableSim();
        }
    });

    startAcceleratedBistableSimAction = new QAction(
            tr("Start &Accelerated Bistable Simulation"), this);
    startAcceleratedBistableSimAction->setShortcut(tr("Ctrl+Alt+B"));
    startAcceleratedBistableSimAction->setStatusTip(
            tr("Start strict-equivalent accelerated Bistable simulation"));
    connect(startAcceleratedBistableSimAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput(startAcceleratedBistableSimAction)) {
            simulationManager->slotAcceleratedBistableSim();
        }
    });

    startCoherenceSimAction = new QAction(tr("Start Co&herence Simulation"), this);
    startCoherenceSimAction->setShortcut(tr("Ctrl+Shift+C"));
    startCoherenceSimAction->setStatusTip(tr("Start Coherence Simulation"));
    connect(startCoherenceSimAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput(startCoherenceSimAction)) {
            simulationManager->slotCoherenceSim();
        }
    });

    startAcceleratedCoherenceSimAction = new QAction(
            tr("Start A&ccelerated Coherence Simulation"), this);
    startAcceleratedCoherenceSimAction->setShortcut(tr("Ctrl+Alt+C"));
    startAcceleratedCoherenceSimAction->setStatusTip(
            tr("Start strict-equivalent accelerated Coherence simulation"));
    connect(startAcceleratedCoherenceSimAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput(startAcceleratedCoherenceSimAction)) {
            simulationManager->slotAcceleratedCoherenceSim();
        }
    });

    starBistableSimWithSelectiveAction = new QAction(tr("Start &Bistable with Input Vectors"), this);
    starBistableSimWithSelectiveAction->setShortcut(tr("Ctrl+G"));
    starBistableSimWithSelectiveAction->setStatusTip(tr("Start Bistable with Input Vectors"));
    connect(starBistableSimWithSelectiveAction, &QAction::triggered, this, [this]() {
        inputVectors(starBistableSimWithSelectiveAction);
    });

    startCoherenceSimWithSelectiveAction = new QAction(tr("Start Coherence with &Input Vectors"), this);
    startCoherenceSimWithSelectiveAction->setShortcut(tr("Ctrl+H"));
    startCoherenceSimWithSelectiveAction->setStatusTip(tr("Start Coherence with Input Vectors"));
    connect(startCoherenceSimWithSelectiveAction, &QAction::triggered, this, [this]() {
        inputVectors(startCoherenceSimWithSelectiveAction);
    });

    energyAnalysisAction = new QAction(tr("&Start Energy Analysis…"), this);
    energyAnalysisAction->setShortcut(tr("Ctrl+E"));
    energyAnalysisAction->setStatusTip(tr("Start Energy Analysis"));
    connect(energyAnalysisAction, &QAction::triggered, this, &MainWindow::slotEnergyAnalysis);

    const auto analysisAction = [this](AnalysisHistory &history, const QString &caption,
                                      const QString &menuTitle, const QString &name) {
        auto *action = new QAction(caption, this);
        action->setObjectName(name);
        history.menu = new QMenu(menuTitle, this);
        history.menu->setObjectName(name + "History");
        history.runAgain = new QAction(tr("Run Again"), this);
        connect(action, &QAction::triggered, this, [&history] {
            if (!history.results.isEmpty()) history.menu->actions().first()->trigger();
        });
        connect(history.runAgain, &QAction::triggered, this, [&history] {
            if (!history.results.isEmpty()) history.results.first().rerun->trigger();
        });
        return action;
    };
    showSimulationResultsAction = analysisAction(waveformHistory, tr("Simulation Waveform"),
                                                 tr("Simulation History"), "showSimulationResults");
    showEnergyResultsAction = analysisAction(energyHistory, tr("Energy Results"),
                                             tr("Energy History"), "showEnergyResults");

    waveformHistory.runAgain->setStatusTip(tr("Run the last simulation method on the current layout"));
    energyHistory.runAgain->setStatusTip(tr("Review the previous settings before analyzing the current layout"));

    editVectorsAction = new QAction(tr("Edit Input &Vectors…"), this);
    editVectorsAction->setObjectName("editInputVectors");
    editVectorsAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
    editVectorsAction->setStatusTip(tr("Edit input vectors and run a simulation without saving a file"));
    connect(editVectorsAction, &QAction::triggered, this, [this] { inputVectors(); });

    /******** "添加元胞层"动作 *********/
    addLayerAction = new QAction(QIcon(QDir::toNativeSeparators(":/addLayerAction.png")), tr("&Add Cell Layer"), this);
    addLayerAction->setObjectName("addCellLayer");
    addLayerAction->setToolTip(tr("Add a layer and select it for cell placement"));
    connect(addLayerAction, SIGNAL(triggered()), this, SLOT( slotAddLayer() ));
    
    /******** "删除元胞层"动作 *********/
    deleteLayerAction = new QAction(QIcon(QDir::toNativeSeparators(":/deleteLayerAction.png")), tr("&Delete Cell Layer"), this);
    deleteLayerAction->setObjectName("deleteCellLayer");
    deleteLayerAction->setToolTip(tr("Delete the active layer and all cells on it"));
    connect(deleteLayerAction, SIGNAL(triggered()), this, SLOT( slotDeleteLayer() ));
    
    /******** "layer comboBox" *********/
    layerComboBox = new LayerComboBox(this); 
    layerComboBox->setObjectName(QStringLiteral("layerComboBox"));
    layerComboBox->setToolTip(tr("Choose the layer to edit or show and hide individual layers"));
    connect(layerComboBox, SIGNAL(currentActiveIndex(int)), this, SLOT(slotLayerActiveChanged(int)));
    connect(layerComboBox, SIGNAL(currentIndexChanged(int)), this, SLOT(slotLayerActiveChanged(int)));
    
    /******** "clock comboBox" *********/
    clockComboBox = new QComboBox(this);
    clockComboBox->setObjectName("clockPhase");
    clockComboBox->installEventFilter(this);
    clockComboBox->setToolTip(tr("Set the clock phase for selected cells and new placements"));
    for (int phase = 0; phase < 4; ++phase)
        clockComboBox->addItem(qca_palette::phaseSwatch(phase), tr("Phase %1").arg(phase), phase);
    clockComboBox->addItem(qca_palette::phaseSwatch(-1), tr("Unassigned"), -1);
    connect(clockComboBox, qOverload<int>(&QComboBox::currentIndexChanged), this, &MainWindow::slotClockIndexChanged);
    // Re-selecting the displayed phase must also apply it to a new selection.
    // The slot records history only when a cell actually changes phase.
    connect(clockComboBox, qOverload<int>(&QComboBox::activated), this, &MainWindow::slotClockIndexChanged);

    //view mode
    selectModeButton = new QToolButton;
    selectModeButton->setText(tr("Select"));
    selectModeButton->setToolTip(tr("Click a cell to select it or drag a box around several cells"));
    selectModeButton->setCheckable(true);
    selectModeButton->setChecked(true);

    insertModeButton = new QToolButton;
    insertModeButton->setText(tr("Insert"));
    insertModeButton->setToolTip(tr("Choose a cell in the library, then click the canvas to place it"));
    insertModeButton->setCheckable(true);
    insertModeButton->setChecked(false);

    dragModeButton = new QToolButton;
    dragModeButton->setText(tr("Pan"));
    dragModeButton->setToolTip(tr("Drag to pan the canvas without moving cells"));
    dragModeButton->setCheckable(true);
    dragModeButton->setChecked(false);

    auto configureViewModeButton = [](QToolButton *button) {
        button->setAutoRaise(false);
    };
    configureViewModeButton(selectModeButton);
    configureViewModeButton(insertModeButton);
    configureViewModeButton(dragModeButton);

    viewModeButtonGroup = new QButtonGroup(this);
    viewModeButtonGroup->setExclusive(true);
    viewModeButtonGroup->addButton(selectModeButton);
    viewModeButtonGroup->addButton(insertModeButton);
    viewModeButtonGroup->addButton(dragModeButton);

    connect(selectModeButton, &QToolButton::toggled, this, &MainWindow::viewModeChange);
    connect(insertModeButton, &QToolButton::toggled, this, &MainWindow::viewModeChange);
    connect(dragModeButton, &QToolButton::toggled, this, &MainWindow::viewModeChange);

    placeRouteMenu = new QMenu(tr("Place && Route"), this);
    placeRouteMenu->setToolTipsVisible(true);
    for (const auto method : LayoutMethods::all) {
        if (method == LayoutMethods::combinational.front()) placeRouteMenu->addSection(tr("Combinational"));
        if (method == LayoutMethods::sequential.front()) placeRouteMenu->addSection(tr("Sequential"));
        auto *action = placeRouteMenu->addAction(LayoutMethods::icon(method), LayoutMethods::title(method));
        action->setStatusTip(LayoutMethods::description(method));
        action->setToolTip(action->statusTip());
        connect(action, &QAction::triggered, this, [this, method] { configureLayout(method); });
    }

    placeRouteButton = new QToolButton(this);
    placeRouteButton->setObjectName(QStringLiteral("primaryAlgorithmButton"));
    placeRouteButton->setText(tr("Place && Route"));
    placeRouteButton->setMenu(placeRouteMenu);
    placeRouteButton->setPopupMode(QToolButton::MenuButtonPopup);
    placeRouteButton->setToolTip(tr("Set up placement and routing from Verilog. Use the arrow to choose an algorithm."));
    connect(placeRouteButton, &QToolButton::clicked, this, &MainWindow::slotGenerateFromVerilogSource);
    const auto enableLayout = [this](bool enabled) {
        placeRouteButton->setEnabled(enabled);
        placeRouteMenu->menuAction()->setEnabled(enabled);
        refreshWorkspace();
    };
    connect(verilogHandler, &VerilogHandler::operationStarted, this, [enableLayout] { enableLayout(false); });
    connect(verilogHandler, &VerilogHandler::operationFinished, this, [this, enableLayout] {
        enableLayout(true);
        adaptWorkspace();
        if (!layoutInfoDock->isHidden()) layoutInfoDock->raise();
    });
    connect(verilogHandler, &VerilogHandler::operationFailed, this, [enableLayout] { enableLayout(true); });

    // cell-level layout graph generation
    generateCellLevelLayoutGraph = new QAction(QIcon(QDir::toNativeSeparators(":/cameraColor.png")), tr("Export Layout as SVG or PDF…"), this);
    generateCellLevelLayoutGraph->setObjectName("exportCellLayout");
    generateCellLevelLayoutGraph->setStatusTip(tr("Save cell-level layout as SVG or cropped PDF"));
    connect(generateCellLevelLayoutGraph, &QAction::triggered, verilogHandler, &VerilogHandler::generateSVG);

    contractCellLevelIoAction = new QAction(tr("Shorten I/O Wires"), this);
    contractCellLevelIoAction->setCheckable(true);
    contractCellLevelIoAction->setStatusTip(
        tr("Shorten input and output wires and remove unused crossovers. Uncheck to restore the original layout."));
    contractCellLevelIoAction->setToolTip(contractCellLevelIoAction->statusTip());
    connect(contractCellLevelIoAction, &QAction::toggled,
            this, [this](bool checked) {
                setCellLevelIoContractionEnabled(checked);
            });
}

void MainWindow::createMenus()
{
    /******** "文件"菜单 *********/
    fileMenu = menuBar()->addMenu(tr("&File"));
    auto *newMenu = fileMenu->addMenu(tr("&New"));
    newAction->setText(tr("FCN · QCA Design"));
    newMenu->addAction(newAction);
    const auto openMolecular = [this](const QString &path) {
        if (tabHost) {
            tabHost->openMolecularTab(path);
            return;
        }
        auto *host = new TabbedMainWindow;
        host->setAttribute(Qt::WA_DeleteOnClose);
        host->openMolecularTab(path);
        host->show();
    };
    newMenu->addAction(tr("MolFCN · SIM(7) Design"), this, [openMolecular] {
        openMolecular({});
    }, QKeySequence("Ctrl+Shift+N"))->setObjectName("newMolecularDesign");
    newMenu->addAction(tr("MolFCN · 2×2 Switch"), this, [openMolecular] {
        openMolecular(":/molecular/examples/switch_2x2.qll");
    })->setObjectName("newMolecularSwitch");
    newMenu->addAction(tr("MolFCN · 32-lane FPGA"), this, [this] {
        auto *host = tabHost ? tabHost : new TabbedMainWindow;
        if (!tabHost) host->setAttribute(Qt::WA_DeleteOnClose);
        host->openArray32Tab();
        if (!tabHost) host->show();
    })->setObjectName("newArray32");
    fileMenu->addAction(openAction);
    fileMenu->addAction(saveAction);
    fileMenu->addAction(saveAsAction);

    /******** "编辑"菜单 *********/
    editMenu = menuBar()->addMenu(tr("&Edit"));
    editMenu->addAction(copyAction);
    editMenu->addAction(cutAction);
    editMenu->addAction(pasteAction);
    editMenu->addAction(deleteAction);
    editMenu->addSeparator();
    editMenu->addAction(undoAction);
    editMenu->addAction(redoAction);

    /******** "视图"菜单 *********/
    viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->setObjectName("viewMenu");
    connect(new PreviewSelector(view, viewMenu), &PreviewSelector::modeSelected, view, &QCADView::setPreviewMode);
    viewMenu->addAction(toggleCellGridAction);
    viewMenu->addAction(toggleClockGridAction);
    viewMenu->addAction(toggleHighQualityViewAction);
    viewMenu->addAction(toggleStatusBarAction);
    viewMenu->addAction(captureFullScreen);
    viewMenu->addAction(generateCellLevelLayoutGraph);

    /******** "工具"菜单 *********/
    toolsMenu = menuBar()->addMenu(tr("&Tools"));
    if (placeRouteMenu != nullptr) {
        toolsMenu->addMenu(placeRouteMenu);
        toolsMenu->addSeparator();
    }
    toolsMenu->addAction(addLayerAction);
    toolsMenu->addAction(deleteLayerAction);
    toolsMenu->addSeparator();
    toolsMenu->addAction(contractCellLevelIoAction);
    toolsMenu->addAction(encodeClockPhasesAction);
    viewStructureAction = toolsMenu->addAction(tr("View clock zones and cell layers in 3D"),
                                              this, &MainWindow::showStructure3DView);
    viewStructureAction->setIconText(tr("3D View"));
    viewStructureAction->setToolTip(viewStructureAction->text());
    toolsMenu->addSeparator();
    /******** "仿真"菜单 *********/
    auto *simulationMenu = menuBar()->addMenu(tr("&Simulation"));
    simulationMenu->setObjectName("simulationMenu");
    simulationMenu->addAction(startBistableSimAction);
    simulationMenu->addAction(startAcceleratedBistableSimAction);
    simulationMenu->addSeparator();
    simulationMenu->addAction(startCoherenceSimAction);
    simulationMenu->addAction(startAcceleratedCoherenceSimAction);
    simulationMenu->addSeparator();
    simulationMenu->addAction(editVectorsAction);
    simulationMenu->addAction(starBistableSimWithSelectiveAction);
    simulationMenu->addAction(startCoherenceSimWithSelectiveAction);
    simulationMenu->addAction(simulationSettingsAction);
    simulationMenu->addSeparator();
    simulationMenu->addAction(showSimulationResultsAction);
    simulationMenu->addAction(waveformHistory.runAgain);
    simulationMenu->addMenu(waveformHistory.menu);
    simulationMenu->addSeparator();
    auto *openWave = simulationMenu->addAction(tr("Open Waveform…"));
    openWave->setObjectName("openWaveform");
    connect(openWave, &QAction::triggered, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Open waveform"), {},
                                                       tr("Simulation results (*.rst)"));
        if (!path.isEmpty()) WaveformWindow::openStandalone(path);
    });

    auto *recentWaves = simulationMenu->addMenu(tr("Recent Waveforms"));
    recentWaves->setObjectName("recentWaveforms");
    connect(recentWaves, &QMenu::aboutToShow, recentWaves, [recentWaves] {
        WaveformWindow::populateRecentFiles(recentWaves);
    });

    auto *energyMenu = menuBar()->addMenu(tr("E&nergy Analysis"));
    energyMenu->setObjectName("energyMenu");
    energyMenu->addAction(energyAnalysisAction);
    energyMenu->addSeparator();
    energyMenu->addAction(showEnergyResultsAction);
    energyMenu->addAction(energyHistory.runAgain);
    energyMenu->addMenu(energyHistory.menu);
    updateAnalysisMenus();

    auto *help = menuBar()->addMenu(tr("&Help"));
    help->setObjectName("helpMenu");
    auto *updates = help->addAction(tr("Check for Updates…"));
    updates->setObjectName("checkForUpdates");
    updates->setStatusTip(tr("Check GitHub for a newer stable release of iFCN"));
    connect(updates, &QAction::triggered, this, [this] {
        UpdateDialog::check(window());
    });
    auto *references = help->addAction(tr("Research Timeline…"));
    references->setObjectName("algorithmReferences");
    references->setStatusTip(tr("Find papers, copy citations and open the iFCN source code"));
    connect(references, &QAction::triggered, this, [this] {
        AlgorithmReferencesDialog dialog(this);
        dialog.exec();
    });
    auto *contact = help->addAction(tr("Contact Us…"));
    contact->setObjectName("contactUs");
    contact->setStatusTip(tr("Email suggestions or open an issue on GitHub"));
    connect(contact, &QAction::triggered, this, [this] {
        ContactUsDialog dialog(this);
        dialog.exec();
    });
}

void MainWindow::createToolBars()
{
    workspaceEncodeButton = new QToolButton(this);
    workspaceEncodeButton->setDefaultAction(encodeClockPhasesAction);
    workspaceEncodeButton->setObjectName(QStringLiteral("workspaceEncodeButton"));
    workspaceEncodeButton->setAccessibleName(encodeClockPhasesAction->text());

    workspaceStructureButton = new QToolButton(this);
    workspaceStructureButton->setDefaultAction(viewStructureAction);
    workspaceStructureButton->setObjectName(QStringLiteral("workspaceStructureButton"));
    workspaceStructureButton->setAccessibleName(viewStructureAction->iconText());

    ioContractionCheckBox = new QCheckBox(tr("Shorten I/O"), this);
    ioContractionCheckBox->setObjectName(QStringLiteral("workspaceIoContractCheckBox"));
    ioContractionCheckBox->setAccessibleName(contractCellLevelIoAction->text());
    ioContractionCheckBox->setToolTip(contractCellLevelIoAction->statusTip());
    connect(ioContractionCheckBox, &QCheckBox::toggled,
            this, [this](bool checked) {
                setCellLevelIoContractionEnabled(checked);
            });

    workspaceTool = addToolBar(tr("Workspace"));
    workspaceTool->setObjectName(QStringLiteral("workspaceToolBar"));
    workspaceTool->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
    workspaceTool->setFloatable(false);
    workspaceTool->setMovable(false);
    workspaceTool->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    workspaceTool->addAction(undoAction);
    workspaceTool->addAction(redoAction);

    workspaceTool->addSeparator();
    workspaceTool->addAction(addLayerAction);
    workspaceTool->addAction(deleteLayerAction);
    workspaceTool->addWidget(layerComboBox);
    workspaceTool->addSeparator();
    workspaceTool->addWidget(selectModeButton);
    workspaceTool->addWidget(insertModeButton);
    workspaceTool->addWidget(dragModeButton);
    workspaceTool->addSeparator();
    workspaceTool->addAction(toggleCellGridAction);
    workspaceTool->addAction(toggleClockGridAction);
    workspaceTool->addWidget(clockComboBox);
    workspaceTool->addSeparator();
    workspaceTool->addWidget(placeRouteButton);
    workspaceTool->addSeparator();
    workspaceTool->addWidget(ioContractionCheckBox);
    workspaceTool->addWidget(workspaceEncodeButton);
    workspaceTool->addWidget(workspaceStructureButton);
    workspaceTool->addWidget(createToolbarSpacer(workspaceTool));
}
