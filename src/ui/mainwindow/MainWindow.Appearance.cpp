#include "ui/mainwindow/MainWindow.h"
#include "ui/UiScale.h"
#include "ui/widgets/PreferencesDialog.h"
#include "ui/widgets/VerilogSourceEditor.h"
#include "ui/widgets/CircuitSchematicView.h"
#include <QApplication>
#include <QButtonGroup>
#include <QDockWidget>
#include <QMenu>
#include <QLineEdit>
#include <QAbstractItemView>
#include <QTabBar>
#include <QTableWidget>
#include <QHeaderView>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QStatusBar>
#include <QPainter>
#include <QSettings>
#include <QSignalBlocker>
#include <QSvgRenderer>
#include <QToolButton>
#include <QTimer>

namespace {
constexpr int toolIconSize = 26;
constexpr int activityIconSize = 31;

// Make every panel reachable even when the window is short at high zoom.
class ActivityBar final : public QToolBar {
public:
    using QToolBar::QToolBar;
    void fitButtons()
    {
        const int scale = UiScale::workspacePercent(window()->size());
        const bool compact = window()->width() < 900;
        const int width = UiScale::px(compact ? 38 : 48, scale);
        const int count = actions().size() - 1; // Exclude the expanding spacer.
        if (count <= 0) return;
        const int height = qBound(20, (this->height() - UiScale::px(12, scale)) / count, width);
        const int icon = qMin(UiScale::px(compact ? 25 : activityIconSize, scale), height - 5);
        setFixedWidth(width + 1);
        setIconSize(QSize(icon, icon));
        for (auto *action : actions()) {
            if (auto *button = qobject_cast<QToolButton *>(widgetForAction(action)))
                button->setFixedSize(width, height);
        }
    }
protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QToolBar::resizeEvent(event);
        fitButtons();
    }
};

QIcon svgIcon(const QString &drawing, int size)
{
    const QString svg = QStringLiteral(
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' "
        "stroke-linecap='round' stroke-linejoin='round' stroke-width='1.65'>%1</svg>").arg(drawing);
    QSvgRenderer renderer(svg.toUtf8());
    QPixmap image(size * 2, size * 2);
    image.setDevicePixelRatio(2);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter, QRectF(0, 0, size, size));
    painter.end();
    QIcon result(image);
    // Fusion's automatic disabled tint is close to the normal icon on dark toolbars.
    QPainter fade(&image);
    fade.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    fade.fillRect(image.rect(), QColor(0, 0, 0, 85));
    fade.end();
    result.addPixmap(image, QIcon::Disabled);
    return result;
}

QIcon symbol(const char *path, int size)
{
    return svgIcon(QStringLiteral("<path fill='none' stroke='%1' d='%2'/>")
                   .arg(UiScale::isDark() ? "#c4ccd5" : "#344355", path), size);
}

void icon(QAction *action, const char *path, int size = toolIconSize)
{
    UiScale::onChanged(action, [=] { action->setIcon(symbol(path, UiScale::px(size))); });
}
}

void MainWindow::createAppearanceControls()
{
    using namespace UiScale;
    onChanged(this, [this] {
        const int size = px(toolIconSize);
        const QString blue = isDark() ? "#82baff" : "#3874bd";
        newAction->setIcon(svgIcon(QStringLiteral(
            "<path stroke='%1' fill='%2' d='M6 2h8l5 5v13q0 2-2 2H6q-2 0-2-2V4q0-2 2-2z'/>"
            "<path stroke='%1' fill='none' d='M14 2v5h5M8 14h7m-3.5-3.5v7'/>")
            .arg(blue, isDark() ? "#293d58" : "#e8f3ff"), size));
        openAction->setIcon(svgIcon(QStringLiteral(
            "<path stroke='%1' fill='%1' d='M2 18V6q0-2 2-2h5l2 2h8q1 0 1 2v11H3z'/>"
            "<path fill='#fff5cf' d='M4 8h14v5H4z'/>"
            "<path stroke='%1' fill='#ffce70' d='M2 19l2.5-8q.3-1 1.5-1h15q1.5 0 1 1.5L19.5 20H3q-1 0-1-1z'/>")
            .arg(isDark() ? "#dba24d" : "#b77a24"), size));
        saveAction->setIcon(svgIcon(QStringLiteral(
            "<path fill='%1' stroke='%1' d='M5 3h12l4 4v12q0 2-2 2H5q-2 0-2-2V5q0-2 2-2z'/>"
            "<path fill='%2' d='M7 3h9v6H7zM6 20v-6q0-1 1-1h10q1 0 1 1v6z'/>"
            "<path fill='none' stroke='%1' d='M13 4v3M9 16h6'/>")
            .arg(blue, isDark() ? "#243651" : "#fff"), size));
    });
    icon(copyAction, "M9 8h12v14H9zM6 16H3V2h12v3");
    icon(cutAction, "M9 7a3 3 0 1 1-6 0a3 3 0 1 1 6 0M9 17a3 3 0 1 1-6 0a3 3 0 1 1 6 0M9 8l12 11M9 16L21 5");
    icon(pasteAction, "M9 5H5v17h14V5h-4M9 2h6v5H9zM9 12h6m-6 4h4");
    icon(deleteAction, "M3 6h18M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7m4-7v7");
    icon(undoAction, "M9 5L3 11l6 6M4 11h10c4 0 7 2 7 8");
    icon(redoAction, "M15 5l6 6-6 6M20 11H10c-4 0-7 2-7 8");
    icon(showSimulationResultsAction, "M2 17h4V6h6v11h6V6h4");
    icon(showEnergyResultsAction, "M14 2L4 14h7l-1 8 10-12h-7z");
    icon(addLayerAction, "M2 7l9-5 9 5-9 5zM2 12l9 5M2 17l9 5M14 17h8M18 13v8");
    icon(deleteLayerAction, "M2 7l9-5 9 5-9 5zM2 12l9 5M2 17l9 5M14 17h8");
    icon(toggleCellGridAction, "M3 3h18v18H3zM3 9h18M3 15h18M9 3v18M15 3v18");
    icon(toggleClockGridAction, "M22 12a10 10 0 1 1-20 0a10 10 0 1 1 20 0M12 6v6l4 3");
    UiScale::onChanged(this, [this] {
        const int size = UiScale::px(toolIconSize);
        selectModeButton->setIcon(symbol("M5 2l15 12-8 1-4 7z", size));
        insertModeButton->setIcon(symbol("M3 3h12v12H3zM12 18h10M17 13v10", size));
        dragModeButton->setIcon(symbol("M12 2v20M2 12h20M8 6l4-4 4 4M8 18l4 4 4-4M6 8l-4 4 4 4M18 8l4 4-4 4", size));
    });

    auto *preferences = fileMenu->addAction(tr("Preferences…"));
    preferences->setObjectName("preferences");
    preferences->setToolTip(tr("Change the theme, language, interface zoom and visible panels"));
    preferences->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    preferences->setMenuRole(QAction::PreferencesRole);
    preferences->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    addAction(preferences);
    auto *panels = viewMenu->addMenu(tr("Appearance"));
    panels->setObjectName("appearanceMenu");
    viewMenu->addSeparator();
    auto zoomAction = [this](QString name, QString text, int step, QList<QKeySequence> keys) {
        auto *action = viewMenu->addAction(text);
        action->setObjectName(name);
        action->setShortcuts(keys);
        action->setStatusTip(step == 0 ? tr("Reset interface zoom to 100%")
                                      : step > 0 ? tr("Zoom in the interface") : tr("Zoom out the interface"));
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        addAction(action);
        connect(action, &QAction::triggered, this, [step] {
            UiScale::setPercent(step == 0 ? 100 : UiScale::percent() + step);
        });
        UiScale::onChanged(action, [action, step] {
            action->setEnabled(step == 0 || (step > 0 ? UiScale::percent() < 150 : UiScale::percent() > 70));
        });
    };
    zoomAction("zoomWindowIn", tr("Zoom In"), 10, {QKeySequence("Ctrl++"), QKeySequence("Ctrl+=")});
    zoomAction("zoomWindowOut", tr("Zoom Out"), -10, {QKeySequence("Ctrl+-")});
    zoomAction("zoomWindowReset", tr("Reset Zoom"), 0, {QKeySequence("Ctrl+0")});

    auto *activity = new ActivityBar(tr("Activity Bar"), this);
    activity->setObjectName("activityBar");
    activity->setStyleSheet("QToolBar { padding: 0; spacing: 1px; }");
    activity->setMovable(false);
    activity->setFloatable(false);
    addToolBar(Qt::LeftToolBarArea, activity);
    auto addPanel = [this, panels, activity](QString name, QString title, QWidget *widget,
                                             const char *path = nullptr, QDialog **floating = nullptr) {
        auto *action = panels->addAction(title);
        action->setObjectName("panel_" + name);
        action->setData(name);
        action->setToolTip(tr("Show or hide %1").arg(title));
        action->setCheckable(true);
        const bool defaultVisible = widget != verilogSourceDock;
        action->setProperty("defaultVisible", defaultVisible);
        if (widget->objectName().isEmpty()) widget->setObjectName(name);
        panelActions << action;
        if (path) {
            if (qobject_cast<QDockWidget *>(widget)) toolsMenu->addAction(action);
            icon(action, path, activityIconSize);
            activity->addAction(action);
        }
        const auto show = [this, widget, floating](bool visible) {
            widget->setProperty("autoFolded", false);
            if (floating && *floating) {
                if (visible) restoreDockContent(qobject_cast<QDockWidget *>(widget), floating);
                else closeDockContent(qobject_cast<QDockWidget *>(widget), floating);
            } else {
                widget->setVisible(visible);
                if (visible && qobject_cast<QDockWidget *>(widget)) widget->raise();
            }
            if (widget == structure3DDock && visible) updateStructure3DView();
            if (widget == customStatusBar) {
                statusBar()->setVisible(visible);
                QSignalBlocker block(toggleStatusBarAction);
                toggleStatusBarAction->setChecked(visible);
            }
        };
        const QString key = "panels/" + name;
        const bool initial = UiScale::settings().value(key, defaultVisible).toBool();
        action->setChecked(initial);
        action->setProperty("panel", QVariant::fromValue(widget));
        if (!initial) show(false);
        connect(action, &QAction::toggled, this, show);
        connect(action, &QAction::triggered, this, [key, name, widget, this](bool visible) {
            widget->setProperty("pinnedOpen", visible);
            widget->setProperty("forceCompact", visible && !widget->property("hadSpace").toBool());
            UiScale::settings().setValue(key, visible);
            for (auto *widget : QApplication::allWidgets()) {
                auto *editor = qobject_cast<MainWindow *>(widget);
                if (!editor || editor == this) continue;
                for (auto *other : editor->panelActions) {
                    if (other->data().toString() != name) continue;
                    auto *panel = other->property("panel").value<QWidget *>();
                    if (panel->property("autoFolded").toBool()) {
                        // A different tab may have less room for this panel.
                        if (!visible) panel->setProperty("autoFolded", false);
                    } else {
                        other->setChecked(visible);
                    }
                    break;
                }
            }
        });
        widget->setProperty("panelAction", QVariant::fromValue(action));
        const auto sync = [action, widget, floating] {
            QSignalBlocker block(action);
            action->setChecked(!widget->isHidden() || (floating && *floating && (*floating)->isVisible()));
        };
        connect(panels, &QMenu::aboutToShow, this, sync);
        if (auto *dock = qobject_cast<QDockWidget *>(widget))
            connect(dock, &QDockWidget::visibilityChanged, this, sync);
        if (auto *bar = qobject_cast<QToolBar *>(widget))
            connect(bar, &QToolBar::visibilityChanged, this, sync);
        if (widget == customStatusBar)
            connect(toggleStatusBarAction, &QAction::toggled, this, [action](bool visible) {
                if (action->isChecked() != visible) action->trigger();
            });
    };
    addPanel("activity", tr("Activity Bar"), activity);
    addPanel("workspace", tr("Workspace Toolbar"), workspaceTool);
    addPanel("status", tr("Status Bar"), customStatusBar);
    panels->addSeparator();
    addPanel("library", tr("Cell Library"), toolBox, "M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z");
    addPanel("source", tr("Verilog Source"), verilogSourceDock, "M8 6l-6 6 6 6M16 6l6 6-6 6M14 3l-4 18", &verilogSourceFloatWindow);
    addPanel("circuit", tr("Circuit Structure"), circuitSchematicDock, "M9 3h6v5H9zM2 16h6v5H2zM16 16h6v5h-6zM12 8v4m-7 4v-4h14v4", &circuitSchematicFloatWindow);
    addPanel("layout", tr("Layout Info"), layoutInfoDock, "M3 3h18v18H3zM3 9h18M3 15h18M10 9v12", &layoutInfoFloatWindow);
    addPanel("phase", tr("Phase Codes"), phaseCodecDock, "M22 12A10 10 0 1 1 2 12a10 10 0 0 1 20 0M12 5v7l4 3", &phaseCodecFloatWindow);
    addPanel("structure", tr("3D Structure"), structure3DDock, "M12 2l9 5v10l-9 5-9-5V7zM3 7l9 5 9-5M12 12v10", &structure3DFloatWindow);
    auto *space = new QWidget;
    space->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    activity->addWidget(space);
    icon(preferences, "M3 6h4m5 0h9M3 12h10m5 0h3M3 18h4m5 0h9M7 4h5v4H7zM13 10h5v4h-5zM7 16h5v4H7z", activityIconSize);
    activity->addAction(preferences);
    connect(preferences, &QAction::triggered, this, [this] {
        PreferencesDialog dialog(this, panelActions);
        dialog.exec();
    });

    clockComboBox->setMinimumContentsLength(8);
    connect(splitter, &QSplitter::splitterMoved, this, [this](int, int index) {
        if (index == 1 && toolBox->isVisible()) {
            libraryWidth = qRound(toolBox->width() * 100.0 / qMin(110, UiScale::workspacePercent(window()->size())));
            UiScale::settings().setValue("workspace/library", libraryWidth);
        }
        if (index == 2 && verilogSourceDock->isVisible()) {
            sourceFraction = double(verilogSourceDock->width()) / qMax(1, verilogSourceDock->width() + view->width());
            UiScale::settings().setValue("workspace/source", sourceFraction);
        }
    });
    connect(circuitSchematicView->scene(), &QGraphicsScene::sceneRectChanged,
            this, &MainWindow::requestInspectorFit);
    connect(logicSchematicView->scene(), &QGraphicsScene::sceneRectChanged,
            this, &MainWindow::requestInspectorFit);
    phaseCodecTable->viewport()->installEventFilter(this);
    circuitSchematicDock->installEventFilter(this);
    for (auto *dock : {circuitSchematicDock, phaseCodecDock, layoutInfoDock, structure3DDock})
        connect(dock, &QDockWidget::visibilityChanged, this, &MainWindow::requestInspectorFit);
    UiScale::onChanged(this, [this] {
        // Applying the application stylesheet can reset explicit control fonts
        // after a synchronous resize has already consumed the new zoom.
        if (isVisible() || workspaceWidth >= 0) adaptWorkspace(true);
        view->viewport()->update();
    });
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    if (!panelActions.isEmpty()) adaptWorkspace();
}

void MainWindow::mousePressEvent(QMouseEvent *event)
{
    draggingInspector = cursor().shape() == Qt::SplitHCursor;
    draggingInspectorSplit = cursor().shape() == Qt::SplitVCursor
        && circuitSchematicDock->isVisible() && event->pos().x() >= circuitSchematicDock->x()
        && qAbs(event->pos().y() - circuitSchematicDock->geometry().bottom()) <= UiScale::px(8);
    QMainWindow::mousePressEvent(event);
}

void MainWindow::mouseReleaseEvent(QMouseEvent *event)
{
    QMainWindow::mouseReleaseEvent(event);
    if (draggingInspectorSplit) {
        draggingInspectorSplit = false;
        auto *lower = visibleInspectorTab();
        const int top = circuitSchematicDock->height();
        if (lower && top > 0 && lower->height() > 0) {
            inspectorTopFraction = double(top) / (top + lower->height());
            UiScale::settings().setValue("workspace/top", inspectorTopFraction);
        }
    }
    if (!draggingInspector) return;
    draggingInspector = false;
    for (auto *dock : {circuitSchematicDock, layoutInfoDock, phaseCodecDock, structure3DDock}) {
        if (!dock->isHidden()) {
            inspectorFraction = double(dock->width()) / qMax(1, width());
            UiScale::settings().setValue("workspace/right", inspectorFraction);
            break;
        }
    }
}

void MainWindow::requestInspectorFit()
{
    // Coalesce dock and viewport changes. Qt assigns the final dock geometry
    // after its resize event, so using it synchronously causes a feedback loop.
    if (inspectorFitPending || draggingInspectorSplit) return;
    inspectorFitPending = true;
    QTimer::singleShot(0, this, [this] {
        inspectorFitPending = false;
        fitInspector();
    });
}

void MainWindow::fitInspector()
{
    if (draggingInspectorSplit || !circuitSchematicDock->isVisible()
        || circuitSchematicFloatWindow || circuitSchematicDock->isFloating()) return;
    auto *lower = visibleInspectorTab();
    if (!lower || lower->isFloating()) return;
    const int total = circuitSchematicDock->height() + lower->height();
    if (total <= 0) return;
    int top = qRound(total * (inspectorTopFraction > 0 ? inspectorTopFraction : 0.51));
    auto *schematic = activeSchematic();
    const QRectF bounds = schematic->sceneRect();
    if (inspectorTopFraction == 0 && bounds.isValid()) {
        const int chrome = circuitSchematicDock->height() - schematic->height();
        const int content = qRound(schematic->width() * bounds.height() / bounds.width());
        top = qBound(qRound(total * 0.28), chrome + content + UiScale::px(12), qRound(total * 0.65));
    }
    if (inspectorTopFraction == 0 && lower == phaseCodecDock && phaseCodecTable->rowCount()) {
        // Leave at least one complete phase matrix visible even on a short display.
        const int chrome = lower->height() - phaseCodecTable->viewport()->height();
        const int row = phaseCodecTable->verticalHeader()->minimumSectionSize();
        top = qMin(top, qMax(circuitSchematicDock->minimumSizeHint().height(), total - chrome - row - 4));
    }
    if (qAbs(circuitSchematicDock->height() - top) >= 3) {
        // resizeDocks sizes the whole tab group. The lower dock's height
        // excludes the tab strip between it and the bottom of the workspace.
        const int tabHeight = qMax(0, centralWidget->geometry().bottom() - lower->geometry().bottom());
        resizeDocks({circuitSchematicDock, lower}, {top, total - top + tabHeight}, Qt::Vertical);
    }
}

// Reclaim space when the window narrows. Remember which panes the user
// closed, and only restore panes folded by the previous width change.
void MainWindow::adaptWorkspace(bool refreshStyle)
{
    const int zoom = UiScale::percent();
    if (workspaceWidth == width() && workspaceHeight == height() && workspaceZoom == zoom
        && !panelsNeedLayout && !refreshStyle) return;
    const int scale = UiScale::workspacePercent(window()->size());
    const auto barScale = [](int w, int zoom) {
        return w < 560 ? qMin(74, zoom) : zoom;
    };
    const int toolbarScale = barScale(width(), scale);
    const bool rescaled = refreshStyle || zoom != workspaceZoom || scale != workspaceScale
                          || (width() < 900) != (workspaceWidth < 900);
    const int previousToolbarScale = barScale(workspaceWidth, workspaceScale);
    const int previousToolbarRoom = workspaceWidth * 100 / qMax(80, previousToolbarScale);
    workspaceWidth = width();
    workspaceHeight = height();
    workspaceZoom = zoom;
    workspaceScale = scale;
    const auto px = [scale](int value) { return UiScale::px(value, scale); };
    // The library is a compact palette. Its repeated tiles should not take
    // the same share of the canvas as the main toolbar at large window zoom.
    const int libraryScale = qMin(scale, 110);
    const auto tile = [libraryScale](int value) { return UiScale::px(value, libraryScale); };
    if (rescaled) {
        auto *activity = findChild<QToolBar *>("activityBar");
        if (activity) static_cast<ActivityBar *>(activity)->fitButtons();
        for (auto *button : buttonGroup->buttons()) {
            button->setIconSize(QSize(tile(22), tile(22)));
        }
        for (auto *button : clockSchemeGroup->buttons()) {
            button->setIconSize(QSize(tile(39), tile(39)));
        }
        toolBox->setMinimumWidth(qMax(78, tile(98)));
        splitter->setHandleWidth(qMax(4, px(5)));
        verilogSourceDock->setMinimumWidth(px(160));
        auto *zoomButton = customStatusBar->findChild<QToolButton *>("windowZoom");
        zoomButton->setToolTip(scale < zoom
            ? tr("Window zoom %1% · Adapted to %2% for this window. Click to reset.").arg(zoom).arg(scale)
            : tr("Reset interface zoom to 100%"));
    }
    arrangePanels(scale, rescaled);
    // At minimum zoom the font still has an 8 pt floor.
    const int toolbarRoom = width() * 100 / qMax(toolbarScale, 80);
    // At very small logical resolutions leave the commands and shortcuts
    // in their menus. Keep the placement and clock tools inline.
    const bool minimal = width() < 480;
    const bool showFiles = width() >= 620;
    if (minimal == workspaceTool->actions().contains(undoAction)) {
        const QList<QAction *> history{undoAction, redoAction};
        const QList<QAction *> layers{addLayerAction, deleteLayerAction};
        if (minimal) {
            for (auto *action : history + layers) workspaceTool->removeAction(action);
        } else {
            const auto actions = workspaceTool->actions();
            workspaceTool->insertActions(actions.first(), history);
            for (auto *action : actions)
                if (workspaceTool->widgetForAction(action) == layerComboBox)
                    workspaceTool->insertActions(action, layers);
        }
    }
    if (showFiles != workspaceTool->actions().contains(newAction)) {
        const QList<QAction *> files{newAction, openAction, saveAction};
        if (showFiles) workspaceTool->insertActions(workspaceTool->actions().first(), files);
        else for (auto *action : files) workspaceTool->removeAction(action);
    }
    const bool compact = toolbarRoom < 1450;
    const bool dense = toolbarRoom < 900;
    const bool shortLayer = width() < 720;
    const bool toolbarChanged = toolbarScale != previousToolbarScale
                             || shortLayer != layerComboBox->property("shortLayer").toBool()
                             || compact != (previousToolbarRoom < 1450)
                             || dense != (previousToolbarRoom < 900);
    if (rescaled || toolbarChanged) {
        const auto px = [toolbarScale](int value) { return UiScale::px(value, toolbarScale); };
        const int side = dense ? qMin(px(20), 18) : px(compact ? 24 : toolIconSize);
        workspaceTool->setIconSize(QSize(side, side));
        for (auto *button : {selectModeButton, insertModeButton, dragModeButton})
            button->setIconSize(QSize(side, side));
        for (auto *action : workspaceTool->actions())
            if (action->isSeparator()) action->setVisible(!dense);
        // The read-only field should still fit the translated main layer name.
        const QFontMetrics metrics(UiScale::uiFont(toolbarScale));
        layerComboBox->setProperty("shortLayer", shortLayer);
        if (layerComboBox->GetSelItemText() == "Main Cell Layer")
            layerComboBox->lineEdit()->setText(shortLayer ? tr("Main") : tr("Main Cell Layer"));
        const int layerWidth = metrics.horizontalAdvance(shortLayer ? tr("Main") : tr("Main Cell Layer")) + px(38);
        layerComboBox->setMinimumWidth(qMin(px(126), layerWidth));
        layerComboBox->setMaximumWidth(dense ? layerWidth : px(compact ? 156 : 178));
        const int clockWidth = metrics.horizontalAdvance(clockComboBox->itemText(0)) + px(24) + 26;
        clockComboBox->setMinimumWidth(clockWidth);
        clockComboBox->setMaximumWidth(qMax(clockWidth, px(dense ? 100 : compact ? 114 : 136)));
        const auto sheet = compact ? UiScale::style(
            "QToolBar { spacing: 1px; padding: 2px; }"
            "QToolBar QToolButton { padding: 0; }"
            "QToolBar QToolButton#moreLayoutTools { padding: 0 18px 0 4px; }"
            "QToolBar QToolButton#clockZoneButton { padding: 0 15px 0 2px; }"
            "QToolBar QToolButton#clockZoneButton::menu-button { width: 14px; }"
            "QToolBar QToolButton#primaryAlgorithmButton { padding: 2px 14px 2px 6px; }"
            "QToolBar QToolButton#primaryAlgorithmButton::menu-button { width: 16px; }"
            "QToolBar QComboBox::drop-down { width: 18px; }"
            "QToolBar QToolButton, QToolBar QComboBox { min-height: 18px; }"
            "QToolBar QComboBox { padding: 2px 3px; }", toolbarScale) : QString();
        if (workspaceTool->styleSheet() != sheet) workspaceTool->setStyleSheet(sheet);
    }
    // Set fonts after stylesheets, since polishing a new tab can restore
    // the application's full-size font on tool buttons and combo boxes.
    if (rescaled || toolbarChanged) {
        const auto text = UiScale::uiFont(scale);
        const auto toolbarFont = UiScale::uiFont(toolbarScale);
        const auto libraryFont = UiScale::font(10, libraryScale);
        setFont(text);
        toolBox->setFont(libraryFont);
        // A stylesheet can block parent font inheritance. Only resize this
        // workspace's controls, leaving separate dialogs and scene text alone.
        const auto menuStyle = (scale < zoom || scale < 100) ? UiScale::style(
            "QMenu { padding: 2px; }"
            "QMenu::item { padding: 2px 12px 2px 5px; }"
            "QMenu::separator { margin: 2px 4px; }", scale) : QString();
        for (auto *control : findChildren<QWidget *>()) {
            if (auto *menu = qobject_cast<QMenu *>(control)) {
                if (menu->parentWidget() && menu->parentWidget()->window() == window()
                    && menu->styleSheet() != menuStyle)
                    menu->setStyleSheet(menuStyle);
                menu->setFont(text);
                continue;
            }
            if (control->window() != window() || control == phaseCodecTable) continue;
            if (qobject_cast<QAbstractButton *>(control) || qobject_cast<QLabel *>(control)
                || qobject_cast<QComboBox *>(control) || qobject_cast<QLineEdit *>(control)
                || qobject_cast<QTabBar *>(control) || qobject_cast<QAbstractItemView *>(control))
                control->setFont(toolBox->isAncestorOf(control) ? libraryFont :
                                 workspaceTool->isAncestorOf(control) ? toolbarFont : text);
        }
        if (auto *code = qobject_cast<VerilogSourceEditor *>(verilogSourceEditor))
            code->setWorkspaceScale(scale);
    }

    // Measure the live Qt controls so longer translations and font metrics
    // cannot push the layer selector or Place & Route into the overflow.
    // Allow labels to return in steps while growing, and fold them immediately
    // when they no longer fit.
    if (!rescaled && !toolbarChanged && toolbarRoom / 48 == previousToolbarRoom / 48
        && workspaceTool->sizeHint().width() <= width()) return;
    auto *grid = qobject_cast<QToolButton *>(workspaceTool->widgetForAction(toggleCellGridAction));
    auto *zones = qobject_cast<QToolButton *>(workspaceTool->widgetForAction(toggleClockGridAction));
    const auto labels = [](std::initializer_list<QToolButton *> buttons, bool visible) {
        for (auto *button : buttons)
            button->setToolButtonStyle(visible ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
    };
    const auto fits = [this] {
        workspaceTool->layout()->invalidate();
        return workspaceTool->sizeHint().width() <= width();
    };
    const auto utilities = [this](bool visible) {
        for (auto *action : workspaceTool->actions()) {
            auto *widget = workspaceTool->widgetForAction(action);
            if (widget == ioContractionCheckBox || (widget &&
                    (widget->objectName() == "workspaceStructureButton" ||
                     widget->objectName() == "workspaceEncodeButton")))
                action->setVisible(visible);
        }
    };
    placeRouteButton->setText(tr("Place && Route"));
    labels({selectModeButton, insertModeButton, dragModeButton, grid, zones}, !dense);
    moreLayoutTools->setVisible(false);
    utilities(!compact);
    if (compact || !fits()) {
        utilities(false);
        moreLayoutTools->setVisible(!dense);
        if (!dense && !fits()) moreLayoutTools->setVisible(false);
    }
    if (!dense && !fits()) labels({grid, zones}, false);
    if (!dense && !fits()) labels({selectModeButton, insertModeButton, dragModeButton}, false);
    if (!fits()) placeRouteButton->setText(tr("P&&R"));
    if (showFiles && !fits()) {
        for (auto *action : {newAction, openAction, saveAction}) workspaceTool->removeAction(action);
    }
}
