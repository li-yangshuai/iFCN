#include "ui/mainwindow/MainWindow.h"
#include "ui/widgets/AlgorithmReferencesDialog.h"
#include "ui/widgets/UpdateDialog.h"
#include "ui/widgets/LayoutDialog.h"
#include <QMenuBar>
#include <QDockWidget>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QKeySequence>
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
    button->setMinimumSize(58, 28);
    return button;
}
} // namespace

bool MainWindow::prepareSimulationInput()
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
    saveAction->setShortcut(tr("Ctrl+S"));
    saveAction->setShortcuts(QKeySequence::Save);
    saveAction->setStatusTip(tr("Save a file"));
    connect(saveAction, SIGNAL(triggered()), this, SLOT( slotSave() ));

    /******** "另存为"动作 *********/
    saveAsAction = new QAction(QIcon(QDir::toNativeSeparators(":/save.png")), tr("Save&As"), this);
    saveAsAction->setShortcuts(QKeySequence::SaveAs);
    saveAsAction->setStatusTip(tr("Save as a file"));
    connect(saveAsAction, &QAction::triggered, this, &MainWindow::slotSaveAs);

    /******** "复制"动作 *********/
    copyAction = new QAction(QIcon(QDir::toNativeSeparators(":/copy.png")), tr("&Copy"), this);
    copyAction->setShortcut(tr("Ctrl+C"));
    copyAction->setShortcuts(QKeySequence::Copy);
    copyAction->setStatusTip(tr("copy file"));
    connect(copyAction, &QAction::triggered, this, &MainWindow::slotCopyItems);

    /******** "剪切"动作 *********/
    cutAction = new QAction(QIcon(QDir::toNativeSeparators(":/cut.png")), tr("&Cut"), this);
    cutAction->setShortcut(tr("Ctrl+X"));
    cutAction->setShortcuts(QKeySequence::Cut);
    cutAction->setStatusTip(tr("cut file"));
    connect(cutAction, &QAction::triggered, this, &MainWindow::slotCutItems);

    /******** "剪切"动作 *********/
    pasteAction = new QAction(QIcon(QDir::toNativeSeparators(":/paste.png")), tr("&Paste"), this);
    pasteAction->setShortcut(tr("Ctrl+V"));
    pasteAction->setShortcuts(QKeySequence::Paste);
    pasteAction->setStatusTip(tr("paste file"));
    connect(pasteAction, &QAction::triggered, this, &MainWindow::slotPasteItems);

    /******** "删除"动作 *********/
    deleteAction = new QAction(QIcon(QDir::toNativeSeparators(":/delete.png")), tr("&Delete"), this);
    deleteAction->setShortcut(tr("Delete"));
    deleteAction->setStatusTip(tr("delete cell item from scene"));
    connect(deleteAction, SIGNAL(triggered()), this, SLOT(slotDeleteItem()));

    undoAction = new QAction(tr("&Undo"), this);
    undoAction->setShortcuts(QKeySequence::Undo);
    undoAction->setStatusTip(tr("undo last edit"));
    connect(undoAction, &QAction::triggered, this, &MainWindow::slotUndo);

    redoAction = new QAction(tr("&Redo"), this);
    redoAction->setShortcuts(QKeySequence::Redo);
    redoAction->setStatusTip(tr("redo last undone edit"));
    connect(redoAction, &QAction::triggered, this, &MainWindow::slotRedo);

    /******** "时钟网格视图"动作 *********/
    toggleClockGridAction = new QAction(tr("Clock Grid"), this);
    toggleClockGridAction->setCheckable(true);
    toggleClockGridAction->setChecked(true);
    toggleClockGridAction->setStatusTip(tr("Show or hide clock grid"));
    connect(toggleClockGridAction, &QAction::toggled, this, &MainWindow::slotToggleClockGrid);

    /******** "高清视图"动作 *********/
    toggleHighQualityViewAction = new QAction(tr("HD"), this);
    toggleHighQualityViewAction->setCheckable(true);
    toggleHighQualityViewAction->setChecked(false);
    toggleHighQualityViewAction->setStatusTip(tr("Toggle high-quality rendering for the view"));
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
        if (prepareSimulationInput()) {
            simulationManager->slotBistableSim();
        }
    });

    startAcceleratedBistableSimAction = new QAction(
            tr("Start &Accelerated Bistable Simulation"), this);
    startAcceleratedBistableSimAction->setShortcut(tr("Ctrl+Alt+B"));
    startAcceleratedBistableSimAction->setStatusTip(
            tr("Start strict-equivalent accelerated Bistable simulation"));
    connect(startAcceleratedBistableSimAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput()) {
            simulationManager->slotAcceleratedBistableSim();
        }
    });

    startCoherenceSimAction = new QAction(tr("&Start Coherence Simulation"), this);
    startCoherenceSimAction->setShortcut(tr("Ctrl+Shift+C"));
    startCoherenceSimAction->setStatusTip(tr("Start Coherence Simulation"));
    connect(startCoherenceSimAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput()) {
            simulationManager->slotCoherenceSim();
        }
    });

    startAcceleratedCoherenceSimAction = new QAction(
            tr("Start A&ccelerated Coherence Simulation"), this);
    startAcceleratedCoherenceSimAction->setShortcut(tr("Ctrl+Alt+C"));
    startAcceleratedCoherenceSimAction->setStatusTip(
            tr("Start strict-equivalent accelerated Coherence simulation"));
    connect(startAcceleratedCoherenceSimAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput()) {
            simulationManager->slotAcceleratedCoherenceSim();
        }
    });

    starBistableSimWithSelectiveAction = new QAction(tr("&Start Bistable With Selective Simulation"));
    starBistableSimWithSelectiveAction->setShortcut(tr("Ctrl+G"));
    starBistableSimWithSelectiveAction->setStatusTip(tr("Start Bistable With Selective Simulation"));
    connect(starBistableSimWithSelectiveAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput()) {
            simulationManager->slotBistableSimWithSelective();
        }
    });

    startCoherenceSimWithSelectiveAction = new QAction(tr("&Start Coherence With Selective Simulation"));
    startCoherenceSimWithSelectiveAction->setShortcut(tr("Ctrl+H"));
    startCoherenceSimWithSelectiveAction->setStatusTip(tr("Start Coherence With Selective Simulation"));
    connect(startCoherenceSimWithSelectiveAction, &QAction::triggered, this, [this]() {
        if (prepareSimulationInput()) {
            simulationManager->slotCoherenceSimWithSelective();
        }
    });

    energyAnalysisAction = new QAction(tr("&Energy Analysis"), this);
    energyAnalysisAction->setShortcut(tr("Ctrl+E"));
    energyAnalysisAction->setStatusTip(tr("Start Energy Analysis"));
    connect(energyAnalysisAction, &QAction::triggered, this, &MainWindow::slotEnergyAnalysis);

    SimWithSelective = new QAction(tr("Edit Input &Vectors…"), this);
    SimWithSelective->setShortcut(tr("Ctrl+F"));
    SimWithSelective->setStatusTip(tr("Edit input vectors for selective simulations"));
    connect(SimWithSelective, &QAction::triggered, this, [this] {
        // Rebuild after renames, deletions and undo, in the same order as QCA export.
        QVector<QString> names;
        const auto &fast = scene->fastCellsByLayer();
        for (int i = 0; i < layers.size(); ++i) {
            if (scene->hasFastRender() && i < fast.size()) {
                for (const auto &cell : fast[i])
                    if (cell.type == CellType::InputCell) names.append(cell.name);
            } else {
                for (auto *item : layers[i]) {
                    const auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
                    if (cell && cell->myCellType == CellType::InputCell)
                        names.append(QString::fromStdString(simon::name(*cell)));
                }
            }
        }
        setInputNames(names);
        simulationManager->slotSimWithSelective();
    });

    connect(this, &MainWindow::savedinputname, simulationManager, &SimulationManager::slotSavedinputname);
    
    /******** "添加元胞层"动作 *********/
    addLayerAction = new QAction(QIcon(QDir::toNativeSeparators(":/addLayerAction.png")), tr("&AddLayer"), this);
    addLayerAction->setStatusTip(tr("add cell layer"));
    connect(addLayerAction, SIGNAL(triggered()), this, SLOT( slotAddLayer() ));
    
    /******** "删除元胞层"动作 *********/
    deleteLayerAction = new QAction(QIcon(QDir::toNativeSeparators(":/deleteLayerAction.png")), tr("&DeleteLayer"), this);
    deleteLayerAction->setStatusTip(tr("delete cell layer"));
    connect(deleteLayerAction, SIGNAL(triggered()), this, SLOT( slotDeleteLayer() ));
    
    /******** "layer comboBox" *********/
    layerComboBox = new LayerComboBox(this); 
    layerComboBox->setObjectName(QStringLiteral("layerComboBox"));
    layerComboBox->setMinimumSize(148, 30);
    layerComboBox->setMaximumWidth(210);
    connect(layerComboBox, SIGNAL(currentActiveIndex(int)), this, SLOT(slotLayerActiveChanged(int)));
    connect(layerComboBox, SIGNAL(currentIndexChanged(int)), this, SLOT(slotLayerActiveChanged(int)));
    
    /******** "clock comboBox" *********/
    clockComboBox = new QComboBox(this); 
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock0.png")), tr("Clock0"), 0);
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock1.png")), tr("Clock1"), 1);
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock2.png")), tr("Clock2"), 2);
    clockComboBox->addItem(QIcon(QDir::toNativeSeparators(":/clock3.png")), tr("Clock3"), 3);
    clockComboBox->addItem(tr("No Phase (-1)"), -1);
    connect(clockComboBox, SIGNAL(currentIndexChanged(int)), this, SLOT( slotClockIndexChanged(int) ));

    //view mode
    viewLabel = new QLabel(tr("Mode"));
    viewLabel->setObjectName(QStringLiteral("viewModeLabel"));
    viewLabel->setMinimumHeight(28);
    viewLabel->setStyleSheet(QStringLiteral("background: transparent;"));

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
        button->setMinimumSize(50, 28);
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
        view->setStartPanelEnabled(enabled && currentMode == EditMode::Select);
    };
    connect(verilogHandler, &VerilogHandler::operationStarted, this, [enableLayout] { enableLayout(false); });
    connect(verilogHandler, &VerilogHandler::operationFinished, this, [this, enableLayout] {
        enableLayout(true);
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
    fileMenu = menuBar()->addMenu("&File");
    fileMenu->addAction(newAction);
    fileMenu->addAction(openAction);
    fileMenu->addAction(saveAction);
    fileMenu->addAction(saveAsAction);
    
    fileMenu->addSeparator();

    /******** "编辑"菜单 *********/
    editMenu = menuBar()->addMenu("&Edit");
    editMenu->addAction(copyAction);
    editMenu->addAction(cutAction);
    editMenu->addAction(pasteAction);
    editMenu->addAction(deleteAction);
    editMenu->addSeparator();
    editMenu->addAction(undoAction);
    editMenu->addAction(redoAction);

    /******** "视图"菜单 *********/
    viewMenu = menuBar()->addMenu("&View");
    viewMenu->addAction(toggleClockGridAction);
    viewMenu->addAction(toggleHighQualityViewAction);
    viewMenu->addAction(toggleStatusBarAction);
    viewMenu->addAction(captureFullScreen);
    viewMenu->addAction(generateCellLevelLayoutGraph);

    /******** "工具"菜单 *********/
    toolsMenu = menuBar()->addMenu("&Tools");
    if (placeRouteMenu != nullptr) {
        toolsMenu->addMenu(placeRouteMenu);
        toolsMenu->addSeparator();
    }
    toolsMenu->addAction(contractCellLevelIoAction);
    toolsMenu->addSeparator();
    if (verilogSourceDock != nullptr ||
        circuitSchematicDock != nullptr ||
        phaseCodecDock != nullptr ||
        layoutInfoDock != nullptr ||
        structure3DDock != nullptr) {
        if (verilogSourceDock != nullptr) {
            toolsMenu->addAction(verilogSourceDock->toggleViewAction());
        }
        if (circuitSchematicDock != nullptr) {
            toolsMenu->addAction(circuitSchematicDock->toggleViewAction());
        }
        if (phaseCodecDock != nullptr) {
            toolsMenu->addAction(phaseCodecDock->toggleViewAction());
        }
        if (layoutInfoDock != nullptr) {
            toolsMenu->addAction(layoutInfoDock->toggleViewAction());
        }
        if (structure3DDock != nullptr) {
            toolsMenu->addAction(structure3DDock->toggleViewAction());
        }
    }

    /******** "仿真"菜单 *********/
    simulationMenu = menuBar()->addMenu("&Simulation");
    simulationMenu->addAction(startBistableSimAction);
    simulationMenu->addAction(startAcceleratedBistableSimAction);
    simulationMenu->addAction(starBistableSimWithSelectiveAction);
    simulationMenu->addSeparator();
    simulationMenu->addAction(startCoherenceSimAction);
    simulationMenu->addAction(startAcceleratedCoherenceSimAction);
    simulationMenu->addAction(startCoherenceSimWithSelectiveAction);
    simulationMenu->addSeparator();
    simulationMenu->addAction(energyAnalysisAction);

    simulationMenu->addAction(SimWithSelective);
    simulationMenu->addSeparator();
    auto *openWave = simulationMenu->addAction(tr("Open Waveform…"));
    openWave->setObjectName("openWaveform");
    connect(openWave, &QAction::triggered, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Open waveform"), {},
                                                       tr("Simulation results (*.rst)"));
        if (!path.isEmpty()) onSimulationFinished(path);
    });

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
}

void MainWindow::createToolBars()
{
    /******** "文件"工具栏 *********/
    fileTool = addToolBar("File");
    fileTool->setObjectName(QStringLiteral("fileToolBar"));
    fileTool->setFloatable(false);
    fileTool->setMovable(false);
    fileTool->setIconSize(QSize(20, 20));
    fileTool->addAction(newAction);
    fileTool->addAction(openAction);
    fileTool->addAction(saveAction);

    /******** "编辑"工具栏 *********/
    editTool = addToolBar("Edit");
    editTool->setObjectName(QStringLiteral("editToolBar"));
    editTool->setFloatable(false);
    editTool->setMovable(false);
    editTool->setIconSize(QSize(20, 20));
    editTool->addAction(copyAction);
    editTool->addAction(cutAction);
    editTool->addAction(pasteAction);
    editTool->addAction(deleteAction);
    editTool->addAction(undoAction);
    editTool->addAction(redoAction);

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
    ioContractionCheckBox->setMinimumWidth(ioContractionCheckBox->sizeHint().width() + 8);
    connect(ioContractionCheckBox, &QCheckBox::toggled,
            this, [this](bool checked) {
                setCellLevelIoContractionEnabled(checked);
            });

    /******** central workspace toolbar *********/
    addToolBarBreak(Qt::TopToolBarArea);
    workspaceTool = addToolBar("Workspace");
    workspaceTool->setObjectName(QStringLiteral("workspaceToolBar"));
    workspaceTool->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
    workspaceTool->setFloatable(false);
    workspaceTool->setMovable(false);
    workspaceTool->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    editTool->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    editTool->addWidget(createToolbarSpacer(editTool));
    editTool->addWidget(ioContractionCheckBox);
    editTool->addWidget(encodeButton);
    editTool->addWidget(structureButton);
    editTool->addSeparator();
    editTool->addWidget(placeRouteButton);
    workspaceTool->addWidget(viewLabel);
    workspaceTool->addWidget(selectModeButton);
    workspaceTool->addWidget(insertModeButton);
    workspaceTool->addWidget(dragModeButton);
    workspaceTool->addAction(toggleClockGridAction);
    workspaceTool->addAction(toggleHighQualityViewAction);
    workspaceTool->addWidget(createToolbarSpacer(workspaceTool));
    workspaceTool->addAction(addLayerAction);
    workspaceTool->addAction(deleteLayerAction);
    workspaceTool->addWidget(layerComboBox);
    workspaceTool->addWidget(clockComboBox);

    layersTool = workspaceTool;
    clockTool = workspaceTool;
    viewTool = workspaceTool;
    verilogTool = workspaceTool;
}
