#include "ui/mainwindow/MainWindow.h"
#include "ui/widgets/LayeredStructure3DView.h"
#include "ui/mainwindow/DesignFile.h"
#include "layout/FixedClock.h"
#include <QAbstractButton>
#include <QButtonGroup>
#include "ui/mainwindow/MainWindow.Constants.h"
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QDockWidget>
#include <QEvent>
#include <QPlainTextEdit>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QSettings>
#include <QTimer>

namespace {
void enableDropTarget(QWidget *widget, QObject *filter)
{
    if (widget == nullptr) {
        return;
    }
    widget->setAcceptDrops(true);
    widget->installEventFilter(filter);
}
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), 
                                          currentMode(EditMode::Select),
                                          simulationManager(new SimulationManager),
                                          verilogHandler(new VerilogHandler(this)),
                                          gateLevelMapping(new GateLevelMapping(this))
{
    createViewAndScene();
    createActions();
    createMenus();
    createToolBars();
    initialDesign();
    createToolBox();
    createAppearanceControls();
    setupWorkspace();
    connectEditActions();
    resetUndoHistory();

    enableDropTarget(this, this);
    enableDropTarget(centralWidget, this);
    enableDropTarget(splitter, this);
    enableDropTarget(toolBox, this);
    enableDropTarget(view, this);
    enableDropTarget(view != nullptr ? view->viewport() : nullptr, this);
    // Intercept local design files before QPlainTextEdit inserts their URLs as text.
    enableDropTarget(verilogSourceEditor, this);
    enableDropTarget(verilogSourceEditor ? verilogSourceEditor->viewport() : nullptr, this);

    connect(scene, SIGNAL(cellItemInserted(QCADCellItem *)), this, SLOT(slotCellItemInserted(QCADCellItem *)));
    connect(scene, &QGraphicsScene::changed, this, [this](const QList<QRectF> &) {
        if (view != nullptr) {
            view->setEmptyStateVisible(!currentCanvasHasItemsOrData());
        }
    });
    connect(scene, &QCADScene::clockRegionsChanged, this, [this]() {
        canAppendCellToSnapshot = false;
        // QCADScene may be hosted inside TabbedMainWindow, so its view's top-level
        // window is not necessarily this MainWindow.  Update the empty-state card
        // from the signal instead of relying on QCADScene's window cast.
        if (view != nullptr) {
            view->setEmptyStateVisible(!currentCanvasHasItemsOrData());
        }
        if (phaseCodecPreviewActive) {
            updatePhaseCodecPreview();
        }
        if (structure3DView && !structure3DView->visibleRegion().isEmpty()) {
            updateStructure3DView();
        }
    });
    connect(gateLevelMapping, &GateLevelMapping::mappingLoaded, this, [this]() {
        // Reflect the loaded template without clicking the editing tools.
        // Their click handlers replace the routed phase map with a full canvas.
        const auto &metadata = gateLevelMapping->metadata;
        const bool sequential = gateLevelMapping->resolvedMappingMode() == MappingMode::Sequential;
        const bool fixedFeedback = metadata.value("clocking mode") == "use_fixed";
        const auto scheme = FixedClock::scheme(metadata.value("clock scheme"));
        const QString name = sequential ? (fixedFeedback ? QStringLiteral("USE") : QString())
                                        : (scheme ? FixedClock::name(*scheme) : QString());
        clockSchemeGroup->setExclusive(false);
        for (auto *button : clockSchemeGroup->buttons())
            button->setChecked(!name.isEmpty() && button->text() == name);
        clockSchemeGroup->setExclusive(true);
        if (!name.isEmpty()) {
            if (!sequential) layoutOptions.clockScheme = name;
            toggleClockGridAction->setChecked(true);
        }
        updateCircuitSchematicFromMapping(*gateLevelMapping);
        // The scene is populated before the new mapping (including its clock
        // period) replaces the previous one.
        if (phaseCodecPreviewActive) updatePhaseCodecPreview();
        if (structure3DView && !structure3DView->visibleRegion().isEmpty()) {
            updateStructure3DView();
        }
    });
    // connect(scene, SIGNAL(clockPhaseInserted(QCADClockScheme *)), this, SLOT(slotQCADClockScheme(QCADClockScheme *)));

    QSettings settings;
    QString fileName = settings.value(kMostRecentFile).toString();
    setCurrentFile(QString());
    if (!fileName.isEmpty() && fileName != tr("Unnamed")) {
        QTimer::singleShot(0, this, [this, fileName]() {
            if (startupRestoreEnabled && curFile.isEmpty() && !isWindowModified()) {
                loadFile(fileName);
            }
        });
    }

}


MainWindow::~MainWindow()
{
    // QGraphicsScene emits selectionChanged when it destroys selected cells.
    // By then sibling objects used by the selection handlers may be gone.
    QObject::disconnect(scene, nullptr, this, nullptr);
    simulationManager->disposeWhenIdle();
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event != nullptr) {
        switch (event->type()) {
            case QEvent::Close:
                if (watched == chatDock) chatAction->setChecked(false);
                break;
            case QEvent::KeyPress:
                if (!scene->tileSites().isEmpty() && (watched == view || watched == view->viewport())) {
                    const auto *key = static_cast<QKeyEvent *>(event);
                    if (key->modifiers() == Qt::NoModifier) {
                        switch (key->key()) {
                            case Qt::Key_R: tileRotate->click(); return true;
                            case Qt::Key_F: tileMirror->click(); return true;
                            case Qt::Key_Escape: selectModeButton->setChecked(true); return true;
                        }
                    }
                }
                if (currentMode == EditMode::ClockScheme &&
                    (watched == view || watched == view->viewport() || watched == clockComboBox) &&
                    static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
                    selectModeButton->setChecked(true);
                    return true;
                }
                break;
            case QEvent::Resize: {
                const auto *resize = static_cast<QResizeEvent *>(event);
                if ((watched == centralWidget && resize->oldSize().height() != resize->size().height())
                    || (phaseCodecTable && watched == phaseCodecTable->viewport() && phaseCodecTable->rowCount())
                    || (watched == circuitSchematicDock && resize->oldSize().width() != resize->size().width()))
                    requestInspectorFit();
                break;
            }
            case QEvent::MouseButtonDblClick: {
                auto *dock = watched->property("dock").value<QDockWidget *>();
                if (!dock || static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton) break;
                if (dock == verilogSourceDock) togglePanelSize(dock, &verilogSourceFloatWindow);
                if (dock == circuitSchematicDock) togglePanelSize(dock, &circuitSchematicFloatWindow);
                if (dock == layoutInfoDock) togglePanelSize(dock, &layoutInfoFloatWindow);
                if (dock == phaseCodecDock) togglePanelSize(dock, &phaseCodecFloatWindow);
                if (dock == structure3DDock) togglePanelSize(dock, &structure3DFloatWindow);
                return true;
            }
            case QEvent::DragEnter: {
                auto *dragEvent = static_cast<QDragEnterEvent *>(event);
                if (!DesignFile::firstSupportedDrop(dragEvent->mimeData()).isEmpty()) {
                    dragEvent->acceptProposedAction();
                    return true;
                }
                break;
            }
            case QEvent::DragMove: {
                auto *dragEvent = static_cast<QDragMoveEvent *>(event);
                if (!DesignFile::firstSupportedDrop(dragEvent->mimeData()).isEmpty()) {
                    dragEvent->acceptProposedAction();
                    return true;
                }
                break;
            }
            case QEvent::Drop: {
                auto *dropEvent = static_cast<QDropEvent *>(event);
                const QString fileName = DesignFile::firstSupportedDrop(dropEvent->mimeData());
                if (!fileName.isEmpty()) {
                    openLayoutFilePath(fileName);
                    dropEvent->acceptProposedAction();
                    return true;
                }
                break;
            }
            default:
                break;
        }
    }

    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event != nullptr && !DesignFile::firstSupportedDrop(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dragEnterEvent(event);
}

void MainWindow::dragMoveEvent(QDragMoveEvent *event)
{
    if (event != nullptr && !DesignFile::firstSupportedDrop(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dragMoveEvent(event);
}

void MainWindow::dropEvent(QDropEvent *event)
{
    const QString fileName = event != nullptr
        ? DesignFile::firstSupportedDrop(event->mimeData())
        : QString();
    if (!fileName.isEmpty()) {
        openLayoutFilePath(fileName);
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dropEvent(event);
}

void MainWindow::setTabHost(TabbedMainWindow *host)
{
    tabHost = host;
}

void MainWindow::disableStartupRestore()
{
    startupRestoreEnabled = false;
    setCurrentFile(QString());
    refreshLayoutInfoPanel();
}
