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
constexpr int toolIconSize = 23;
constexpr int activityIconSize = 28;

// Make every panel reachable even when the window is short at high zoom.
class ActivityBar final : public QToolBar {
public:
    using QToolBar::QToolBar;
    void fitButtons()
    {
        const int scale = UiScale::workspacePercent(window()->width());
        const bool compact = window()->width() < 900;
        const int width = UiScale::px(compact ? 38 : 48, scale);
        const int count = actions().size() - 1; // Exclude the expanding spacer.
        if (count <= 0) return;
        const int height = qBound(20, (this->height() - UiScale::px(12, scale)) / count, width);
        const int icon = qMin(UiScale::px(compact ? 22 : activityIconSize, scale), height - 5);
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

QIcon symbol(const char *path, int size)
{
    const QString svg = QStringLiteral(
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path fill='none' stroke='%1' stroke-linecap='round' stroke-linejoin='round' "
        "stroke-width='1.65' d='%2'/></svg>").arg(UiScale::isDark() ? "#c4ccd5" : "#344355", path);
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

void icon(QAction *action, const char *path, int size = toolIconSize)
{
    UiScale::onChanged(action, [=] { action->setIcon(symbol(path, UiScale::px(size))); });
}
}

void MainWindow::createAppearanceControls()
{
    using namespace UiScale;
    icon(newAction, "M6 2h8l5 5v15H6zM14 2v6h5M9 14h7m-3.5-3.5v7");
    icon(openAction, "M2 18V5h7l2 2h9v3M2 19l3-9h17l-3 9z");
    icon(saveAction, "M4 3h13l4 4v14H4zM8 3v6h8V3M8 21v-8h9v8");
    icon(copyAction, "M9 8h12v14H9zM6 16H3V2h12v3");
    icon(cutAction, "M9 7a3 3 0 1 1-6 0a3 3 0 1 1 6 0M9 17a3 3 0 1 1-6 0a3 3 0 1 1 6 0M9 8l12 11M9 16L21 5");
    icon(pasteAction, "M9 5H5v17h14V5h-4M9 2h6v5H9zM9 12h6m-6 4h4");
    icon(deleteAction, "M3 6h18M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7m4-7v7");
    icon(undoAction, "M9 5L3 11l6 6M4 11h10c4 0 7 2 7 8");
    icon(redoAction, "M15 5l6 6-6 6M20 11H10c-4 0-7 2-7 8");
    icon(addLayerAction, "M2 7l9-5 9 5-9 5zM2 12l9 5M2 17l9 5M14 17h8M18 13v8");
    icon(deleteLayerAction, "M2 7l9-5 9 5-9 5zM2 12l9 5M2 17l9 5M14 17h8");
    icon(toggleCellGridAction, "M3 3h18v18H3zM3 9h18M3 15h18M9 3v18M15 3v18");
    icon(toggleClockGridAction, "M22 12a10 10 0 1 1-20 0a10 10 0 1 1 20 0M12 6v6l4 3");
    for (auto *button : {selectModeButton, insertModeButton, dragModeButton})
        button->setToolTip(button->text());
    UiScale::onChanged(this, [this] {
        const int size = UiScale::px(toolIconSize);
        selectModeButton->setIcon(symbol("M5 2l15 12-8 1-4 7z", size));
        insertModeButton->setIcon(symbol("M3 3h12v12H3zM12 18h10M17 13v10", size));
        dragModeButton->setIcon(symbol("M12 2v20M2 12h20M8 6l4-4 4 4M8 18l4 4 4-4M6 8l-4 4 4 4M18 8l4 4-4 4", size));
    });

    auto *preferences = fileMenu->addAction(tr("Preferences…"));
    preferences->setObjectName("preferences");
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
        action->setCheckable(true);
        const bool defaultVisible = widget != structure3DDock;
        action->setProperty("defaultVisible", defaultVisible);
        if (widget->objectName().isEmpty()) widget->setObjectName(name);
        panelActions << action;
        if (path) {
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
        if (initial != defaultVisible) show(initial);
        connect(action, &QAction::toggled, this, show);
        connect(action, &QAction::triggered, this, [key, name, this](bool visible) {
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
    addPanel("file", tr("File Toolbar"), fileTool);
    addPanel("edit", tr("Edit Toolbar"), editTool);
    addPanel("workspace", tr("Workspace Toolbar"), workspaceTool);
    addPanel("status", tr("Status Bar"), customStatusBar);
    panels->addSeparator();
    addPanel("library", tr("Cell Library"), toolBox, "M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z");
    addPanel("source", tr("Verilog Source"), verilogSourceDock, "M8 6l-6 6 6 6M16 6l6 6-6 6M14 3l-4 18", &verilogSourceFloatWindow);
    addPanel("circuit", tr("Circuit Structure"), circuitSchematicDock, "M9 3h6v5H9zM2 16h6v5H2zM16 16h6v5h-6zM12 8v4m-7 4v-4h14v4", &circuitSchematicFloatWindow);
    addPanel("layout", tr("Layout Info"), layoutInfoDock, "M3 3h18v18H3zM3 9h18M3 15h18M10 9v12", &layoutInfoFloatWindow);
    addPanel("phase", tr("Phase Codec"), phaseCodecDock, "M22 12A10 10 0 1 1 2 12a10 10 0 0 1 20 0M12 5v7l4 3", &phaseCodecFloatWindow);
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
        if (index == 1 && toolBox->isVisible())
            libraryWidth = qRound(toolBox->width() * 100.0 / qMin(110, UiScale::workspacePercent(width())));
    });
    connect(circuitSchematicView->scene(), &QGraphicsScene::sceneRectChanged,
            this, &MainWindow::requestInspectorFit);
    circuitSchematicDock->installEventFilter(this);
    for (auto *dock : {circuitSchematicDock, phaseCodecDock, layoutInfoDock})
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
        auto *lower = layoutInfoDock->visibleRegion().isEmpty() ? phaseCodecDock : layoutInfoDock;
        const int top = circuitSchematicDock->height();
        if (top > 0 && lower->height() > 0)
            inspectorTopFraction = double(top) / (top + lower->height());
    }
    if (!draggingInspector) return;
    draggingInspector = false;
    for (auto *dock : {circuitSchematicDock, layoutInfoDock, phaseCodecDock}) {
        if (!dock->isHidden()) {
            inspectorFraction = double(dock->width()) / qMax(1, width());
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
    auto *lower = layoutInfoDock->visibleRegion().isEmpty() ? phaseCodecDock : layoutInfoDock;
    if (lower->visibleRegion().isEmpty() || lower->isFloating()) return;
    const int total = circuitSchematicDock->height() + lower->height();
    if (total <= 0) return;
    int top = qRound(total * (inspectorTopFraction > 0 ? inspectorTopFraction : 0.51));
    const QRectF bounds = circuitSchematicView->sceneRect();
    if (inspectorTopFraction == 0 && bounds.isValid()) {
        const int chrome = circuitSchematicDock->height() - circuitSchematicView->height();
        const int content = qRound(circuitSchematicView->width() * bounds.height() / bounds.width());
        top = qBound(qRound(total * 0.28), chrome + content + UiScale::px(12), qRound(total * 0.65));
    }
    if (qAbs(circuitSchematicDock->height() - top) >= 3)
        resizeDocks({circuitSchematicDock, lower}, {top, total - top}, Qt::Vertical);
}

// Reclaim space when the window narrows. Remember which panes the user
// closed, and only restore panes folded by the previous width change.
void MainWindow::adaptWorkspace(bool refreshStyle)
{
    const int zoom = UiScale::percent();
    // Opening a source document should reveal its editor even on a small
    // screen. Hand the space back to the canvas once routing succeeds.
    const bool sourceOnly = !verilogSourceFilePath.isEmpty() && view->isEmptyStateVisible();
    const bool sourceChanged = sourceOnly != workspaceShowsSource;
    workspaceShowsSource = sourceOnly;
    if (workspaceWidth == width() && workspaceHeight == height() && workspaceZoom == zoom
        && !sourceChanged && !refreshStyle) return;
    const int scale = UiScale::workspacePercent(width());
    const bool rescaled = refreshStyle || zoom != workspaceZoom || scale != UiScale::workspacePercent(workspaceWidth)
                          || (width() < 900) != (workspaceWidth < 900);
    const int previous = workspaceWidth * 100 / qMax(1, workspaceZoom);
    const int previousToolbarRoom = workspaceWidth * 100 / qMax(80, workspaceZoom);
    const int previousHeight = workspaceHeight * 100 / qMax(1, workspaceZoom);
    workspaceWidth = width();
    workspaceHeight = height();
    workspaceZoom = zoom;
    const int room = width() * 100 / zoom;
    const int verticalRoom = height() * 100 / zoom;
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
            button->setFixedSize(tile(42), tile(31));
        }
        for (auto *button : clockSchemeGroup->buttons()) {
            button->setIconSize(QSize(tile(39), tile(39)));
            button->setFixedSize(tile(50), tile(45));
        }
        toolBox->setMinimumWidth(tile(98));
        splitter->setHandleWidth(qMax(4, px(5)));
        verilogSourceDock->setMinimumWidth(px(160));
        layerComboBox->setMinimumWidth(px(126));
    }
    const bool showRight = room >= 900 && verticalRoom >= 385;
    const bool hadRight = previous >= 900 && previousHeight >= 385;
    if (hadRight && !showRight)
        phaseWasActive = !phaseCodecDock->visibleRegion().isEmpty();
    const auto fold = [previous](QWidget *widget, bool enough, bool hadSpace) {
        const bool hidden = widget->isHidden();
        if (!enough && (hadSpace || previous < 0) && !hidden) {
            widget->setProperty("autoFolded", true);
            widget->hide();
        } else if (enough && widget->property("autoFolded").toBool()) {
            widget->setProperty("autoFolded", false);
            widget->show();
        }
        if (widget->isHidden() != hidden) {
            auto *action = widget->property("panelAction").value<QAction *>();
            QSignalBlocker block(action);
            action->setChecked(!widget->isHidden());
        }
    };
    fold(toolBox, room >= 750, previous >= 750);
    fold(verilogSourceDock, sourceOnly || room >= 590, sourceChanged || previous >= 590);
    if (!toolBox->isHidden() && (rescaled || (previous < 1050) != (room < 1050) || previous < 750)) {
        auto sizes = splitter->sizes();
        const int target = tile(libraryWidth > 0 ? libraryWidth : (room < 1050 ? 102 : 146));
        sizes[2] = qMax(px(100), sizes.at(2) + sizes.at(0) - target);
        // sizes() reports zero for hidden panes. Keep the editor's share so
        // reopening it does not squeeze the source down to its minimum width.
        if (sizes[1] == 0) sizes[1] = qRound(sizes[2] * 335.0 / 565.0);
        sizes[0] = target;
        splitter->setSizes(sizes);
    }
    for (auto *dock : {circuitSchematicDock, phaseCodecDock, layoutInfoDock}) fold(dock, showRight, hadRight);
    if (!hadRight && showRight) {
        auto *bottom = phaseWasActive && !phaseCodecDock->isHidden() ? phaseCodecDock : layoutInfoDock;
        if (!bottom->isHidden()) bottom->raise();
    }

    // Preserve the user's inspector proportion as the frame changes size.
    const int inspector = qBound(px(252), qRound(width() * inspectorFraction),
                                 qMax(px(252), width() - px(580)));
    for (auto *dock : {circuitSchematicDock, layoutInfoDock, phaseCodecDock}) {
        if (!dock->isHidden()) {
            resizeDocks({dock}, {inspector}, Qt::Horizontal);
            break;
        }
    }
    // At minimum zoom the font still has an 8 pt floor.
    const int toolbarRoom = width() * 100 / qMax(zoom, 80);
    for (auto *action : editTool->actions()) {
        QWidget *widget = editTool->widgetForAction(action);
        if (widget == ioContractionCheckBox) action->setVisible(toolbarRoom >= 690);
        else if (widget && widget->objectName() == "workspaceStructureButton") action->setVisible(toolbarRoom >= 620);
        else if (widget && widget->objectName() == "workspaceEncodeButton") action->setVisible(toolbarRoom >= 550);
    }
    // Qt's toolbar overflow menu cannot host the editable layer and clock
    // widgets. Keep both selectors visible and condense the mode buttons.
    const auto toolbarMode = [](int space) {
        return space < 850 ? 0 : space < 960 ? 1 : space < 1100 ? 2 : 3;
    };
    const int mode = toolbarMode(toolbarRoom);
    const bool compact = mode == 0;
    const bool toolbarChanged = mode != toolbarMode(previousToolbarRoom);
    if (rescaled || toolbarChanged) {
        const int side = px(compact ? 18 : toolIconSize);
        for (auto *bar : {fileTool, editTool, workspaceTool}) {
            bar->setIconSize(QSize(side, side));
            for (auto *action : bar->actions())
                if (action->isSeparator()) action->setVisible(!compact);
        }
        auto *grid = qobject_cast<QToolButton *>(workspaceTool->widgetForAction(toggleCellGridAction));
        auto *zones = qobject_cast<QToolButton *>(clockTool->widgetForAction(toggleClockGridAction));
        for (auto *button : {selectModeButton, insertModeButton, dragModeButton, grid, zones}) {
            button->setIconSize(QSize(side, side));
            const bool iconOnly = compact || (mode == 1 && (button == grid || button == zones));
            button->setToolButtonStyle(iconOnly ? Qt::ToolButtonIconOnly
                                       : mode == 3 ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonTextOnly);
        }
        layerComboBox->setMaximumWidth(px(compact ? 144 : 188));
        clockComboBox->setMaximumWidth(px(compact ? 114 : 150));
        const auto sheet = compact ? UiScale::style(
            "QToolBar { spacing: 1px; padding: 2px; }"
            "QToolBar QToolButton { padding: 2px 1px; }"
            "QToolBar QToolButton#clockZoneButton { padding: 2px 15px 2px 2px; }"
            "QToolBar QToolButton#clockZoneButton::menu-button { width: 14px; }"
            "QToolBar QToolButton#primaryAlgorithmButton { padding: 2px 14px; }"
            "QToolBar QToolButton#primaryAlgorithmButton::menu-button { width: 16px; }"
            "QToolBar QComboBox::drop-down { width: 18px; }"
            "QToolBar QToolButton, QToolBar QComboBox { min-height: 18px; }"
            "QToolBar QComboBox { padding: 2px 3px; }", scale) : QString();
        for (auto *bar : {fileTool, editTool, workspaceTool}) {
            if (bar->styleSheet() != sheet) bar->setStyleSheet(sheet);
        }
    }
    // Set fonts after stylesheets, since polishing a new tab can restore
    // the application's full-size font on tool buttons and combo boxes.
    if (rescaled || toolbarChanged) {
        const auto text = UiScale::uiFont(scale);
        const auto libraryFont = UiScale::font(9, libraryScale);
        setFont(text);
        toolBox->setFont(libraryFont);
        // A stylesheet can block parent font inheritance. Only resize this
        // workspace's controls, leaving separate dialogs and scene text alone.
        for (auto *control : findChildren<QWidget *>()) {
            if (auto *menu = qobject_cast<QMenu *>(control)) {
                menu->setFont(text);
                continue;
            }
            if (control->window() != window() || control == phaseCodecTable) continue;
            if (qobject_cast<QAbstractButton *>(control) || qobject_cast<QLabel *>(control)
                || qobject_cast<QComboBox *>(control) || qobject_cast<QLineEdit *>(control)
                || qobject_cast<QTabBar *>(control) || qobject_cast<QAbstractItemView *>(control))
                control->setFont(toolBox->isAncestorOf(control) ? libraryFont : text);
        }
        if (auto *code = qobject_cast<VerilogSourceEditor *>(verilogSourceEditor))
            code->setWorkspaceScale(scale);
    }
}
