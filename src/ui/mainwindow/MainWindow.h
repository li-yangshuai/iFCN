#ifndef HFUT_GUI_MAINWINDOW_H
#define HFUT_GUI_MAINWINDOW_H

#include <QMainWindow>
#include <QPointer>
#include <QMenu>
#include <QToolBar>
#include <QAction>
#include <QComboBox>
#include <QVector>
#include <QGraphicsScene>
#include <QDebug>
#include "ui/view/QCADView.h"
#include "ui/items/QCADCellItem.h"
#include "ui/widgets/LayerComboBox.h"
#include <QTabWidget>
#include <QBoxLayout>
#include <QSplitter>
#include "ui/view/QCADScene.h"
#include <QCheckBox>
#include <QToolButton>
#include <QButtonGroup>
#include <QLabel>
#include "ui/items/QCADClockScheme.h"
#include <simulation/simon.hpp>
#include <QTableWidget>
#include <QSet>
#include "ui/widgets/waveformwindow.h"
#include "ui/widgets/typewindow.h"
#include "simulation/SimulationManager.h"
#include <QPainter>
#include <QPair>
#include "layout/VerilogHandler.h"
#include "mapping/GateLevelMapping.h"
#include "mapping/CellLevelIoContraction.h"
#include "ui/widgets/CustomStatusBar.h"

using namespace fcngraph;

#include <string>

class TabbedMainWindow;
class QTextStream;
class QTimer;
class CircuitSchematicView;
class LayeredStructure3DView;
class QDockWidget;
class QDialog;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QPlainTextEdit;

class MainWindow : public QMainWindow
{

        Q_OBJECT
public:
        MainWindow(QWidget *parent = 0);
        ~MainWindow();

        bool loadFile(const QString &fileName,
                      bool showStatusMessages = true);    //加载.qca文件
        bool mapIfcnFile(const QString &fileName,
                         bool showStatusMessage = true, GateLevelMapping *prepared = nullptr); //加载.ifcn并映射
        bool exportCellLevelLayout(const QString &outputPath);
        bool exportStructure3DLayout(const QString &outputPath);
        VerilogHandler *graphLayoutHandler() const { return verilogHandler; }
        bool isGatePreview() const { return gateLevelMapping && gateLevelMapping->overviewOnly(); }
        void centerViewOnItems(bool fitToView = true);
        void beginSceneBatchUpdate();
        void endSceneBatchUpdate(bool recenter = true);
        void setInputNames(const QVector<QString> &names);
        void refreshInputNames();
        QString currentFilePath() const;
        bool maybeSave();
        bool hasModifiedVectors() const;
        void setHighQualityMode(bool on);
        void setTabHost(TabbedMainWindow *host);
        void enterManualDesign();
        void pushUndoSnapshot();
        void updateLayoutInfoFromMapping(const GateLevelMapping &mapping);
        void refreshLayoutInfoPanel();
        void updateCircuitSchematicFromMapping(const GateLevelMapping &mapping);
        void updateCircuitSchematicFromRawData(const QString &circuitName,
                                               QMap<int, GateLevelMapping::NodeInfo> nodes,
                                               QMap<QPair<int,int>, QVector<QPoint>> routes,
                                               QHash<QPoint, int> coordPhaseMap,
                                               QMap<QPair<int,int>, QVector<QPoint>> mappedRouteCells,
                                               QMap<QString, QString> metadata = {});
        void updateVerilogSourceFile(const QString &fileName);
        void setVerilogSourceContent(const QString &sourceText, const QString &filePath = QString());
        QString verilogSourceContent() const;
        QString verilogSourcePath() const;
        void disableStartupRestore();
        bool contractCurrentCellLevelIo();
        bool setCellLevelIoContractionEnabled(bool enabled);
        bool saveCellLevelLayoutGraphic(const QString &filePath);
        bool saveCircuitSchematicGraphic(const QString &filePath);
        bool saveStructure3DGraphic(const QString &filePath);
        VerilogHandler *layoutHandler() const { return verilogHandler; }

public:
        void printToStatusBar(const QString &message);
        CustomStatusBar *customStatusBar;

private:
        void updateUi();
        static quint64 packSceneCoord(int x, int y);

private:
        void createViewAndScene();
        void createToolBox();
        QWidget* createPhaseCodecPanel();
        QWidget* createLayoutInfoPanel();
        void createCircuitSchematicDock();
        void createVerilogSourceDock();
        void createPhaseCodecDock();
        void createLayoutInfoDock();
        void createStructure3DDock();
        void floatDockContent(QDockWidget *dock,
                              QDialog **floatWindowPtr,
                              const QString &title,
                              const QSize &size);
        void restoreDockContent(QDockWidget *dock, QDialog **floatWindowPtr);
        void closeDockContent(QDockWidget *dock, QDialog **floatWindowPtr);
        bool currentCanvasHasItemsOrData() const;
        void configureLayout(LayoutMethod method);
        LayoutOptions layoutOptions;
        EnergySettings energySettings;
        QString writeVerilogSourceRunFile(QString *errorMessage) const;
        bool saveVerilogSource(bool saveAs);
        bool saveLayout(bool saveAs = false);
        QWidget* createCellWidget(const QString &text, CellType type, const QString &hint);
        void createTilePage();
        void updateTileTool();
        void insertTile(QPoint center, int phase);
        QWidget *tilePage = nullptr;
        QToolButton *tileRotate = nullptr;
        QToolButton *tileMirror = nullptr;
        QCheckBox *tilePins = nullptr;
        int tileTurns = 0;
        QAbstractButton* createClockSchemeWidget(const QString &text, const QString &image);
        int previousClockButtonId = -1;
        void setEditMode(EditMode mode);
        void setLayoutInfoRows(const QVector<QPair<QString, QString>> &rows);
        qulonglong currentSceneCellCount() const;
        void exportCircuitSchematicSvg();
        void exportStructure3DGraphic();

protected:
        void updateLayerAndCellZValue();

public:
        //ToolBox
        QTabWidget *toolBox;
        QVBoxLayout *verticalLayout;
        QButtonGroup *buttonGroup;
        QButtonGroup *tileGroup = nullptr;
        QButtonGroup* clockSchemeGroup;
        QAbstractButton *clearClockButton;
        QAbstractButton *paintClockButton;
        QSplitter *splitter;
        QWidget* centralWidget;
        QWidget* phaseCodecPanel;
        QWidget* layoutInfoPanel = nullptr;
        //view select mode
        QButtonGroup *viewModeButtonGroup;
        QToolButton *selectModeButton;
        QToolButton *insertModeButton;
        QToolButton *dragModeButton;

        // Placement-and-routing workflow selector.
        QToolButton *placeRouteButton = nullptr;
        QCheckBox *ioContractionCheckBox = nullptr;
        QMenu *placeRouteMenu = nullptr;
        QAction *encodeClockPhasesAction;
        QToolButton *phaseCodecCancelButton;
        QToolButton *phaseCodecShowAllButton;
        QToolButton *phaseCodec3DButton;
        QComboBox *phaseCodecModeComboBox;
        QTableWidget *phaseCodecTable = nullptr;
        QLabel *phaseCodecStatusLabel;
        QTableWidget *layoutInfoTable = nullptr;
        QDockWidget *circuitSchematicDock = nullptr;
        QDockWidget *verilogSourceDock = nullptr;
        QDockWidget *phaseCodecDock = nullptr;
        QDockWidget *layoutInfoDock = nullptr;
        QDockWidget *structure3DDock = nullptr;
        QDialog *circuitSchematicFloatWindow = nullptr;
        QDialog *verilogSourceFloatWindow = nullptr;
        QDialog *phaseCodecFloatWindow = nullptr;
        QDialog *layoutInfoFloatWindow = nullptr;
        QDialog *structure3DFloatWindow = nullptr;
        CircuitSchematicView *circuitSchematicView = nullptr;
        CircuitSchematicView *logicSchematicView = nullptr;
        QTabWidget *schematicTabs = nullptr;
        LayeredStructure3DView *structure3DView = nullptr;
        QTimer *structureRefresh = nullptr;
        QPlainTextEdit *verilogSourceEditor = nullptr;
        QString verilogSourceFilePath;

        //view & scene
        QCADView *view;
        QCADScene *scene;          //通过QGraphicsItem的Z值设置层位置 setZValue() zValue()

        QVector<QVector<QGraphicsItem*>> layers;

        LayerComboBox *layerComboBox;   //用于存储layer信息
        QComboBox *clockComboBox;       //用于存储clock信息

        void checkCellInserted(QVector<QVector<QGraphicsItem*>> &_layers, QCADCellItem* cellItem, int cell_layer, int x_coord, int y_coord);

private:
        EditMode currentMode;

private:
        void createActions();
        void createMenus();
        void createToolBars();
        void createAppearanceControls();
        void toggleChat(bool visible);
        QAction *chatAction = nullptr;
        QDockWidget *chatDock = nullptr;
        int chatWidth = 0;
        void adaptWorkspace(bool refreshStyle = false);
        void requestInspectorFit();
        void fitInspector();
        double inspectorFraction = 0.24;
        double inspectorTopFraction = 0.0; // Zero follows the schematic aspect ratio.
        int libraryWidth = 0;
        double sourceFraction = 335.0 / (335 + 565);
        QDockWidget *lastInspectorTab = nullptr;
        QDockWidget *visibleInspectorTab() const;
        enum class Workspace { Welcome, Manual, Source, Mapped };
        Workspace workspace = Workspace::Welcome;
        bool manualCanvas = false;
        bool sourcePreview = false;
        bool layoutPreviewActive = false;
        struct LogicInput {
            QString text;
            bool registerCut = false;
        };
        LogicInput pendingLogic, mappedLogic;
        CircuitSchematicView *activeSchematic() const;
        void showLogicPreview(const LogicInput &input, bool submitted);
        void setupWorkspace();
        void refreshWorkspace();
        void updateSourcePreview();
        void loadPanelSizes();
        void resetWorkspace();
        void togglePanelSize(QDockWidget *dock, QDialog **floating);
        void arrangePanels(int scale, bool rescaled);
        bool panelsNeedLayout = true;
        int workspaceWidth = -1;
        int workspaceHeight = -1;
        int workspaceZoom = -1;
        int workspaceScale = -1;
        bool draggingInspector = false;
        bool draggingInspectorSplit = false;
        bool inspectorFitPending = false;
        void resizeEvent(QResizeEvent *event) override;
        void mousePressEvent(QMouseEvent *event) override;
        void mouseReleaseEvent(QMouseEvent *event) override;
        QList<QAction *> panelActions;
        int selectedClockPhase() const;
        void loadLayoutAnnotations(const QString &fileName);
        void writeLayoutAnnotations(QTextStream &out) const;

        /********各项菜单栏********/
        QMenu *fileMenu;
        QMenu *editMenu;
        QMenu *viewMenu;
        QMenu *toolsMenu;

        /********各项工具栏********/
        QToolBar *workspaceTool = nullptr;
        QToolButton *workspaceEncodeButton = nullptr;
        QToolButton *workspaceStructureButton = nullptr;
        QAction *viewStructureAction = nullptr;

        /********各项菜单项*********************************/
        /********文件菜单项********/
        QAction *newAction;
        QAction *openAction;
        QAction *saveAction;
        QAction *saveAsAction;

        /********编辑菜单项********/
        QAction *copyAction;
        QAction *cutAction;
        QAction *pasteAction;
        QAction *deleteAction;
        QAction *undoAction;
        QAction *redoAction;

        /********视图菜单项********/
        QAction *toggleCellGridAction;
        QAction *toggleClockGridAction;
        QAction *toggleHighQualityViewAction;
        QAction *toggleStatusBarAction;
        QAction *captureFullScreen;
        QAction *generateCellLevelLayoutGraph;
        QAction *contractCellLevelIoAction = nullptr;

        /********仿真菜单项********/
        SimulationManager *simulationManager;
        QAction *startBistableSimAction;
        QAction *startAcceleratedBistableSimAction;
        QAction *starBistableSimWithSelectiveAction;
        QAction *startCoherenceSimAction;
        QAction *startAcceleratedCoherenceSimAction;
        QAction *startCoherenceSimWithSelectiveAction;
        QAction *energyAnalysisAction;
        QAction *showSimulationResultsAction;
        QAction *showEnergyResultsAction;
        QAction *editVectorsAction;
        QAction *simulationSettingsAction;
        QPointer<Typewindow> vectorEditor;
        // QThread *sthread;              // 线程指针  
        /********帮助菜单项********/
        //添加帮助action
        
        /********layer combobox工具项********/
        QAction *addLayerAction;
        QAction *deleteLayerAction;

        /****** auto P&R *******/
        VerilogHandler *verilogHandler; 

        /***** Mapping */
        GateLevelMapping *gateLevelMapping;

private:
        void writeQcaDesign(QTextStream &out) const;
        QString createAnalysisSnapshot(QString &sourceFileName);
        bool prepareSimulationInput(QAction *engine);
        void inputVectors(QAction *engine = nullptr);
        void clearAnalysisResults();
        void analysisDesignChanged();
        struct AnalysisResult {
            QWidget *window;
            QLabel *warning;
            QAction *rerun;
        };
        struct AnalysisHistory {
            QMenu *menu = nullptr;
            QAction *runAgain = nullptr;
            QList<AnalysisResult> results;
        };
        AnalysisHistory waveformHistory, energyHistory;
        void updateAnalysisMenus();
        void setAnalysisBusy(bool busy);
        void addAnalysisResult(AnalysisHistory &history, QWidget *window,
                               QVBoxLayout *layout, QAction *engine);
        void configureEnergyAnalysis(const EnergySettings &initial);
        QAction *simulationEngine = nullptr;
        QString analysisTitle;
        bool analysisSnapshotStale = false;
        bool analysisForCurrentDesign = false;
        void initialDesign();           //初始化layer[0]
        bool shouldMapIfcnFile(const QString &fileName) const;
        bool saveFile(const QString &fileName, bool updateCurrentFile = true, bool showStatus = true);    //保存.qca文件
        void setCurrentFile(const QString &fileName);   //保存文件名并setDirty(false)
        QString defaultQcaSavePath() const;
        void openLayoutFilePath(const QString &fileName);

        /********初始化数据********/
        QString curFile;    //文件名存储
        QByteArray verilogFileDigest;
        QByteArray layoutFileDigest;
        bool ioContractionRequiresSaveAs = false;
        QString ioContractionSourceFilePath;
        QVector<QString> inputname;
        TabbedMainWindow *tabHost = nullptr;
        bool isBatchUpdating = false;
        bool batchDirtyPending = false;
        bool startupRestoreEnabled = true;
        QVector<QSet<quint64>> batchOccupiedByLayer;

        struct SnapshotCell {
            double x = 0;
            double y = 0;
            int layer = 0;
            int phase = 0;
            CellType type = CellType::NormalCell;
            QString name;
            std::shared_ptr<const simon::QCACell> importedCell;
            QPointF labelShift;
        };

        struct DesignSnapshot {
            qca_tile::Declarations declaredTiles;
            QVector<QString> layerNames;
            QVector<bool> layerVisible;
            int activeLayer = 0;
            int insertedLayer = -1; // Set only when the previous snapshot differs by one append.
            QVector<QVector<SnapshotCell>> cellsByLayer;
            bool fastRender = false;
            QVector<QVector<QCADScene::FastCellRecord>> fastCellsByLayer;
            QVector<QCADScene::ClockRegionRecord> clockRegions;
            int clockButtonId = -1;
            QString layoutClockScheme;
        };

        bool ioContractionPreviewActive = false;
        bool ioContractionOriginalWasFast = false;
        bool ioContractionOriginalDirty = false;
        bool preserveIoContractionPreviewOnSetCurrentFile = false;
        QString ioContractionOriginalFilePath;
        QByteArray ioContractionOriginalDigest;
        QVector<QVector<QCADScene::FastCellRecord>> ioContractionOriginalFastCells;
        QVector<QCADScene::ClockRegionRecord> ioContractionOriginalClockRegions;
        DesignSnapshot ioContractionOriginalSnapshot;
        QVector<DesignSnapshot> ioContractionOriginalHistory;
        int ioContractionOriginalUndoIndex = -1;
        int ioContractionOriginalSavedIndex = -1;

        bool sourceEditTarget = false;
        int savedSnapshotIndex = -1;
        QVector<DesignSnapshot> undoSnapshots;
        int undoSnapshotIndex = -1;
        bool canAppendCellToSnapshot = false;
        bool restoringSnapshot = false;

        struct PhaseCodecTilePreview {
            unsigned int tileX = 0;
            unsigned int tileY = 0;
            QString hex;
        };

        QVector<PhaseCodecTilePreview> phaseCodecTiles;
        QPoint phaseCodecOriginGrid;
        QSize phaseCodecRepeatGrid;
        int phaseCodecBlockSize = 4;
        bool phaseCodecPreviewActive = false;
        QVector<QGraphicsItem*> phaseCodecHighlightItems;
        QVector<QGraphicsItem*> circuitNodeHighlightItems;

        void createEditActions();
        void connectEditActions();
        bool editingSource() const;
        bool copySelectedCells();
        DesignSnapshot captureDesignSnapshot(int insertedLayer = -1) const;
        void recordCellInsertion(int layer);
        bool restoreCellInsertion(const DesignSnapshot &before, const DesignSnapshot &after, bool undo);
        void stepHistory(int direction);
        void appendUndoSnapshot(const DesignSnapshot &snapshot);
        void markDesignModified();
        bool refreshCellCount();
        void restoreDesignSnapshot(const DesignSnapshot &snapshot, bool markDirty);
        void resetUndoHistory();
        void updateLayoutInfoAfterIoContraction(const CellLevelIoContractionStats &stats);
        void restoreOriginalLayoutBeforeIoContraction();
        void clearIoContractionPreviewState();
        void syncIoContractionControls(bool checked);
        void updateEditActions();
        bool snapshotsEqual(const DesignSnapshot &lhs, const DesignSnapshot &rhs) const;
        bool snapshotCellsEqual(const SnapshotCell &lhs, const SnapshotCell &rhs) const;
        bool clockRegionsEqual(const QCADScene::ClockRegionRecord &lhs,
                               const QCADScene::ClockRegionRecord &rhs) const;
        void ensureLayerExists(int layer);
        void addCellToScene(QCADCellItem *cellItem, int layerIndex);
        const fcngraph::phase_codec::PhaseMatrix *mappedClockTemplate(
            const QVector<QCADScene::ClockRegionRecord> &regions) const;
        int selectedPhaseCodecCount(const QVector<QCADScene::ClockRegionRecord> &regions) const;
        QPoint clockRegionGridCoord(const QCADScene::ClockRegionRecord &region) const;
        QRectF phaseCodecTileSceneRect(const PhaseCodecTilePreview &tile) const;
        void resizePhaseTable();
        void updatePhaseCodecPreview();
        void updateStructure3DView();
        void showStructure3DView();
        void clearPhaseCodecHighlight();
        void highlightPhaseCodecTile(const PhaseCodecTilePreview &tile);
        void highlightAllPhaseCodecTiles();
        void clearCircuitNodeHighlight();
        void highlightCircuitNode(int nodeIndex);
        void highlightCircuitEdge(int sourceNodeIndex, int sinkNodeIndex);
        QRectF circuitNodeSceneBlock(const GateLevelMapping::NodeInfo &node) const;

protected:
        void closeEvent(QCloseEvent *event) override;   //重载关闭事件
        bool eventFilter(QObject *watched, QEvent *event) override;
        void dragEnterEvent(QDragEnterEvent *event) override;
        void dragMoveEvent(QDragMoveEvent *event) override;
        void dropEvent(QDropEvent *event) override;
public slots:
        void setDirty(bool on=true);
        void slotAddLayer();
        void slotAddLayer(std::string layerName);

private slots:
        void slotNew();
        void slotOpen();
        bool slotSave();
        bool slotSaveAs();
        void slotDeleteItem();
        void slotCopyItems();
        void slotCutItems();
        void slotPasteItems();
        void slotUndo();
        void slotRedo();

        void slotDeleteLayer();
        void slotClockIndexChanged(int idx);
        void slotLayerActiveChanged(int idx);
        void slotToggleClockGrid(bool on);
        void slotToggleHighQualityView(bool on);
        void toggleStatusBar(bool checked);

        void slotCaptureFullWindow();

        //四种仿真模式
        void onSimulationFinished(const QString &resultFile);
        void onSimulationFailed(const QString &message);
        void slotEnergyAnalysis();
        void onEnergyAnalysisFinished(const EnergyReport &report);
        void onEnergyAnalysisFailed(const QString &message);

        void viewModeChange();

        //toolBox：basic qca cell
        void buttonGroupClicked(int);
        void slotClockSchemeGroupClicked(QAbstractButton * button);
        void slotEncodeClockRegions();
        void slotCancelPhaseCodecEncoding();
        void slotPhaseCodecModeChanged(int idx);
        void slotPhaseCodecTileActivated(int row, int column);
        void slotCircuitNodeActivated(int nodeIndex);
        void slotCircuitEdgeActivated(int sourceNodeIndex, int sinkNodeIndex);
        void slotClearCircuitSelection();
        void slotGenerateFromVerilogSource();

        //scene add cell item
        void slotCellItemInserted(QCADCellItem *cellItem);
        void slotCellItemInserted(QCADCellItem* cellItem, int layerIndex);

signals:
        void designEdited();
        // Clear document-scoped assistant state only when a new design is loaded.
        void documentReplaced();
        void savedname(QString fileName);
        void savedinputname(QVector<QString> inputname);

};

#endif  //HFUT_GUI_MAINWINDOW_H
