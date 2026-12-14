#include "ui/mainwindow/MainWindow.h"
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
        // QCADScene may be hosted inside TabbedMainWindow, so its view's top-level
        // window is not necessarily this MainWindow.  Update the empty-state card
        // from the signal instead of relying on QCADScene's window cast.
        if (view != nullptr) {
            view->setEmptyStateVisible(!currentCanvasHasItemsOrData());
        }
        if (phaseCodecPreviewActive) {
            updatePhaseCodecPreview();
        }
        if (structure3DDock != nullptr && structure3DDock->isVisible()) {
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
        if (structure3DDock != nullptr && structure3DDock->isVisible()) {
            updateStructure3DView();
        }
    });
    // connect(scene, SIGNAL(clockPhaseInserted(QCADClockScheme *)), this, SLOT(slotQCADClockScheme(QCADClockScheme *)));

    QSettings settings;
    QString fileName = settings.value(kMostRecentFile).toString();
    if(fileName.isEmpty() || fileName == tr("Unnamed"))
        setCurrentFile(QString());
    else {
        setCurrentFile(fileName);
        QTimer::singleShot(0, this, [this, fileName]() {
            if (startupRestoreEnabled) {
                loadFile(fileName);
            }
        });
    }

}


MainWindow::~MainWindow()
{
    simulationManager->disposeWhenIdle();
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event != nullptr) {
        switch (event->type()) {
            case QEvent::Resize: {
                const auto *resize = static_cast<QResizeEvent *>(event);
                if (watched == toolBox && toolBox->count() >= 2) {
                    const bool narrow = resize->size().width() < toolBox->fontMetrics().averageCharWidth() * 17;
                    const auto title = narrow ? tr("Cells") : tr("Cell Library");
                    const auto clocks = narrow ? tr("Clocks") : tr("Clocking");
                    if (toolBox->itemText(0) != title) toolBox->setItemText(0, title);
                    if (toolBox->itemText(1) != clocks) toolBox->setItemText(1, clocks);
                }
                if ((watched == centralWidget && resize->oldSize().height() != resize->size().height())
                    || (watched == circuitSchematicDock && resize->oldSize().width() != resize->size().width()))
                    requestInspectorFit();
                break;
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
