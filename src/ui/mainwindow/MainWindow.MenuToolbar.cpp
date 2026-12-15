#include "ui/mainwindow/MainWindow.h"
#include "ui/widgets/AlgorithmReferencesDialog.h"
#include "ui/widgets/ContactUsDialog.h"
#include "ui/widgets/UpdateDialog.h"
#include "ui/widgets/LayoutDialog.h"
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

QToolButton *createWorkspaceToolButton(QWidget *parent,
                                       const QString &text,
                                       const QString &toolTip)
{
    auto *button = new QToolButton(parent);
    button->setText(text);
    button->setToolTip(toolTip);
    button->setAutoRaise(false);
    return button;
}
} // namespace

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
    newAction->setStatusTip(tr("Create a new file"));
    connect(newAction, SIGNAL(triggered()), this, SLOT( slotNew() ));

    /******** "打开"动作 *********/
    openAction = new QAction(QIcon(QDir::toNativeSeparators(":/open.png")), tr("&Open"), this);
    //openAction->setShortcuts(tr("Ctrl+O"));
    openAction->setShortcuts(QKeySequence::Open);
    openAction->setStatusTip(tr("Open a file"));
    connect(openAction, &QAction::triggered, this, &MainWindow::slotOpen);

    /******** "保存"动作 *********/
    saveAction = new QAction(QIcon(QDir::toNativeSeparators(":/save.png")), tr("&Save"), this);
    saveAction->setShortcuts(QKeySequence::Save);
    saveAction->setStatusTip(tr("Save a file"));
    connect(saveAction, &QAction::triggered, this, &MainWindow::slotSave);
    connect(verilogSourceEditor, &QPlainTextEdit::modificationChanged, this, &MainWindow::updateUi);
    verilogSourceEditor->addAction(saveAction);

    /******** "另存为"动作 *********/
    saveAsAction = new QAction(QIcon(QDir::toNativeSeparators(":/save.png")), tr("Save&As"), this);
    saveAsAction->setShortcuts(QKeySequence::SaveAs);
    saveAsAction->setStatusTip(tr("Save as a file"));
    connect(saveAsAction, &QAction::triggered, this, &MainWindow::slotSaveAs);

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
    captureFullScreen = new QAction(QIcon(QDir::toNativeSeparators(":/camera.png")), tr("Capture"), this);
    captureFullScreen->setStatusTip(tr("Capture Full Screen"));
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
        if (prepareSimulationInput(starBistableSimWithSelectiveAction)) {
            simulationManager->slotBistableSimWithSelective();
        }
    });

    startCoherenceSimWithSelectiveAction = new QAction(tr("Start Coherence with &Input Vectors"), this);
    startCoherenceSimWithSelectiveAction->setShortcut(tr("Ctrl+H"));
    startCoherenceSimWithSelectiveAction->setStatusTip(tr("Start Coherence with Input Vectors"));
    connect(startCoherenceSimWithSelectiveAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput(startCoherenceSimWithSelectiveAction)) {
            simulationManager->slotCoherenceSimWithSelective();
        }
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

    SimWithSelective = new QAction(tr("Edit Input &Vectors…"), this);
    SimWithSelective->setShortcut(tr("Ctrl+F"));
    SimWithSelective->setStatusTip(tr("Edit input vectors for selective simulations"));
    connect(SimWithSelective, &QAction::triggered, this, [this] {
        refreshInputNames();
        simulationManager->slotSimWithSelective();
    });

    connect(this, &MainWindow::savedinputname, simulationManager, &SimulationManager::slotSavedinputname);
    
    /******** "添加元胞层"动作 *********/
    addLayerAction = new QAction(QIcon(QDir::toNativeSeparators(":/addLayerAction.png")), tr("&AddLayer"), this);
    addLayerAction->setObjectName("addCellLayer");
    addLayerAction->setToolTip(tr("Add cell layer"));
    connect(addLayerAction, SIGNAL(triggered()), this, SLOT( slotAddLayer() ));
    
    /******** "删除元胞层"动作 *********/
    deleteLayerAction = new QAction(QIcon(QDir::toNativeSeparators(":/deleteLayerAction.png")), tr("&DeleteLayer"), this);
    deleteLayerAction->setObjectName("deleteCellLayer");
    deleteLayerAction->setToolTip(tr("Delete current cell layer"));
    connect(deleteLayerAction, SIGNAL(triggered()), this, SLOT( slotDeleteLayer() ));
    
    /******** "layer comboBox" *********/
    layerComboBox = new LayerComboBox(this); 
    layerComboBox->setObjectName(QStringLiteral("layerComboBox"));
    connect(layerComboBox, SIGNAL(currentActiveIndex(int)), this, SLOT(slotLayerActiveChanged(int)));
    connect(layerComboBox, SIGNAL(currentIndexChanged(int)), this, SLOT(slotLayerActiveChanged(int)));
    
    /******** "clock comboBox" *********/
    clockComboBox = new QComboBox(this);
    clockComboBox->setObjectName("clockPhase");
    clockComboBox->installEventFilter(this);
    clockComboBox->setToolTip(tr("Clock phase for placement and selected cells"));
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock0.png")), tr("Clock0"), 0);
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock1.png")), tr("Clock1"), 1);
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock2.png")), tr("Clock2"), 2);
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock3.png")), tr("Clock3"), 3);
    clockComboBox->addItem(tr("Unassigned"), -1);
    connect(clockComboBox, SIGNAL(currentIndexChanged(int)), this, SLOT( slotClockIndexChanged(int) ));

    //view mode
    selectModeButton = new QToolButton;
    selectModeButton->setText(tr("Select"));
    selectModeButton->setCheckable(true);
    selectModeButton->setChecked(true);

    insertModeButton = new QToolButton;
    insertModeButton->setText(tr("Insert"));
    insertModeButton->setCheckable(true);
    insertModeButton->setChecked(false);

    dragModeButton = new QToolButton;
    dragModeButton->setText(tr("Drag"));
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
    for (const auto method : LayoutMethods::all) {
        if (method == LayoutMethods::combinational.front()) placeRouteMenu->addSection(tr("Combinational"));
        if (method == LayoutMethods::sequential.front()) placeRouteMenu->addSection(tr("Sequential"));
        auto *action = placeRouteMenu->addAction(LayoutMethods::icon(method), LayoutMethods::title(method));
        action->setStatusTip(LayoutMethods::description(method));
        connect(action, &QAction::triggered, this, [this, method] { configureLayout(method); });
    }

    placeRouteButton = new QToolButton(this);
    placeRouteButton->setObjectName(QStringLiteral("primaryAlgorithmButton"));
    placeRouteButton->setText(tr("Place && Route"));
    placeRouteButton->setMenu(placeRouteMenu);
    placeRouteButton->setPopupMode(QToolButton::MenuButtonPopup);
    placeRouteButton->setToolTip(tr("Choose a layout method and configure a Verilog run"));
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
    generateCellLevelLayoutGraph = new QAction(QIcon(QDir::toNativeSeparators(":/cameraColor.png")), tr("Save cell-level layout"), this);
    generateCellLevelLayoutGraph->setStatusTip(tr("Save cell-level layout as SVG or cropped PDF"));
    connect(generateCellLevelLayoutGraph, &QAction::triggered, verilogHandler, &VerilogHandler::generateSVG);

    contractCellLevelIoAction = new QAction(tr("Contract Cell-level IO"), this);
    contractCellLevelIoAction->setCheckable(true);
    contractCellLevelIoAction->setStatusTip(
        tr("Toggle reversible IO contraction for the current cell-level layout"));
    connect(contractCellLevelIoAction, &QAction::toggled,
            this, [this](bool checked) {
                setCellLevelIoContractionEnabled(checked);
            });
}

void MainWindow::createMenus()
{
    /******** "文件"菜单 *********/
    fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->addAction(newAction);
    fileMenu->addAction(openAction);
    fileMenu->addAction(saveAction);
    fileMenu->addAction(saveAsAction);
    
    fileMenu->addSeparator();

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
    toolsMenu->addAction(tr("Encode clock regions"), this, &MainWindow::slotEncodeClockRegions);
    toolsMenu->addAction(tr("Show layered 3D clock and cell structure"), this, &MainWindow::showStructure3DView);
    toolsMenu->addSeparator();
    /******** "仿真"菜单 *********/
    auto *simulationMenu = menuBar()->addMenu(tr("&Simulation"));
    simulationMenu->setObjectName("simulationMenu");
    simulationMenu->addAction(startBistableSimAction);
    simulationMenu->addAction(startAcceleratedBistableSimAction);
    simulationMenu->addAction(starBistableSimWithSelectiveAction);
    simulationMenu->addSeparator();
    simulationMenu->addAction(startCoherenceSimAction);
    simulationMenu->addAction(startAcceleratedCoherenceSimAction);
    simulationMenu->addAction(startCoherenceSimWithSelectiveAction);
    simulationMenu->addSeparator();
    simulationMenu->addAction(SimWithSelective);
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
    auto *references = help->addAction(tr("Algorithm References…"));
    references->setObjectName("algorithmReferences");
    references->setStatusTip(tr("Find papers, copy citations and open the iFCN source code"));
    connect(references, &QAction::triggered, this, [this] {
        AlgorithmReferencesDialog dialog(this);
        dialog.exec();
    });
    auto *contact = help->addAction(tr("Contact Us…"));
    contact->setObjectName("contactUs");
    contact->setStatusTip(tr("Report a bug or suggest a feature on GitHub"));
    connect(contact, &QAction::triggered, this, [this] {
        ContactUsDialog dialog(this);
        dialog.exec();
    });
}

void MainWindow::createToolBars()
{
    auto *encodeButton = createWorkspaceToolButton(this,
                                                   tr("Encode"),
                                                   tr("Encode clock regions"));
    encodeButton->setObjectName(QStringLiteral("workspaceEncodeButton"));
    connect(encodeButton, &QToolButton::clicked,
            this, &MainWindow::slotEncodeClockRegions);

    auto *structureButton = createWorkspaceToolButton(this,
                                                      tr("3D"),
                                                      tr("Show layered 3D clock and cell structure"));
    structureButton->setObjectName(QStringLiteral("workspaceStructureButton"));
    connect(structureButton, &QToolButton::clicked,
            this, &MainWindow::showStructure3DView);

    ioContractionCheckBox = new QCheckBox(tr("IO Contract"), this);
    ioContractionCheckBox->setObjectName(QStringLiteral("workspaceIoContractCheckBox"));
    ioContractionCheckBox->setToolTip(
        tr("Checked: contract IO stems and remove obsolete crossovers; unchecked: restore the original layout"));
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
    workspaceTool->addAction(newAction);
    workspaceTool->addAction(openAction);
    workspaceTool->addAction(saveAction);
    workspaceTool->addSeparator();
    workspaceTool->addAction(undoAction);
    workspaceTool->addAction(redoAction);

    workspaceTool->addWidget(createToolbarSpacer(workspaceTool));
    workspaceTool->addWidget(selectModeButton);
    workspaceTool->addWidget(insertModeButton);
    workspaceTool->addWidget(dragModeButton);
    workspaceTool->addSeparator();
    workspaceTool->addAction(toggleCellGridAction);
    workspaceTool->addAction(toggleClockGridAction);
    workspaceTool->addWidget(clockComboBox);
    workspaceTool->addSeparator();
    workspaceTool->addAction(addLayerAction);
    workspaceTool->addAction(deleteLayerAction);
    workspaceTool->addWidget(layerComboBox);
    workspaceTool->addSeparator();
    workspaceTool->addWidget(placeRouteButton);
    workspaceTool->addWidget(createToolbarSpacer(workspaceTool));

    workspaceTool->addWidget(ioContractionCheckBox);
    workspaceTool->addWidget(encodeButton);
    workspaceTool->addWidget(structureButton);
}
