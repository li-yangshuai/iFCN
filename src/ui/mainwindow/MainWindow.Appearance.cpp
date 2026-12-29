#include "ui/mainwindow/WorkbenchIcons.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/UiScale.h"
#include "ui/widgets/PreferencesDialog.h"
#include "ui/widgets/VerilogSourceEditor.h"
#include "ui/widgets/CircuitSchematicView.h"
#include <QApplication>
#include <QButtonGroup>
#include <QDialog>
#include <QDockWidget>
#include <QFileInfo>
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
constexpr int activityIconSize = 24;

// Work in logical pixels so a high-DPI display and a small window with
// the same usable area get the same controls. Keep document text separate.
bool compactControls(QSize area, int scale)
{
    // Check room for a full toolbar at the requested scale, before shrinking
    // it. Otherwise maximizing at high zoom enlarges even the compact row.
    return area.width() < qMax(1800, UiScale::px(1450, scale)) || area.height() < 950;
}

int controlScale(QSize area, int scale)
{
    if (area.width() < 560) return qMin(74, scale);
    if (area.width() < 1160 || area.height() < 690) return qBound(70, qRound(scale * 0.84), 94);
    if (area.width() < 1460 || area.height() < 810) return qBound(70, qRound(scale * 0.90), 106);
    if (compactControls(area, scale)) return qBound(70, qRound(scale * 0.96), 118);
    return scale;
}

// Make every panel reachable even when the window is short at high zoom.
class ActivityBar final : public QToolBar {
public:
    using QToolBar::QToolBar;
    void setControlScale(int scale, bool compact)
    {
        buttonWidth = qMax(30, UiScale::px(compact ? 38 : 40, scale));
        iconLimit = qMax(16, UiScale::px(compact ? 21 : activityIconSize, scale));
        padding = UiScale::px(12, scale);
        setFixedWidth(buttonWidth + 1);
        fitButtons();
    }
protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QToolBar::resizeEvent(event);
        // QMainWindow is assigning the dock geometry. Only fit the buttons
        // to its height here, never change the rail's own width mid-layout.
        fitButtons();
    }
private:
    int buttonWidth = 0;
    int iconLimit = 0;
    int padding = 0;
    void fitButtons()
    {
        const int count = actions().size() - 1; // Exclude the expanding spacer.
        if (count <= 0 || !buttonWidth) return;
        const int height = qBound(20, (this->height() - padding) / count, buttonWidth);
        const int icon = qMin(iconLimit, height - 5);
        setIconSize(QSize(icon, icon));
        for (auto *action : actions()) {
            if (auto *button = qobject_cast<QToolButton *>(widgetForAction(action)))
                button->setFixedSize(buttonWidth, height);
        }
    }
};

QPixmap svgPixmap(const QString &drawing, int size)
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
    return image;
}

QIcon svgIcon(const QString &drawing, int size)
{
    auto image = svgPixmap(drawing, size);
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
    const auto line = QStringLiteral("<path fill='none' stroke='%1' d='%2'/>");
    const bool dark = UiScale::isDark();
    auto icon = svgIcon(line.arg(dark ? "#c4ccd5" : "#40536a", path), size);
    icon.addPixmap(svgPixmap(line.arg(dark ? "#92c4ff" : "#105ca9", path), size), QIcon::Normal, QIcon::On);
    return icon;
}

void icon(QAction *action, const char *path, int size = toolIconSize)
{
    UiScale::onChanged(action, [=] { action->setIcon(symbol(path, UiScale::px(size))); });
}

// Several panels may be open together. Distinguish them with the glyph
// colour so adjacent checked buttons do not form one long selection bar.
void panelIcon(QAction *action, const char *path)
{
    UiScale::onChanged(action, [=] {
        const int size = UiScale::px(activityIconSize);
        const bool dark = UiScale::isDark();
        const auto glyph = [=](const QString &color) {
            return svgPixmap(QStringLiteral("<path fill='none' stroke='%1' d='%2'/>")
                           .arg(color, path), size);
        };
        QIcon result(glyph(dark ? "#98a5b7" : "#64748a"));
        result.addPixmap(glyph(dark ? "#92c4ff" : "#175ea5"), QIcon::Normal, QIcon::On);
        const auto hover = glyph(dark ? "#f0f3f8" : "#142b49");
        for (auto state : {QIcon::On, QIcon::Off})
            result.addPixmap(hover, QIcon::Active, state);
        action->setIcon(result);
    });
}
}

QPixmap WorkbenchIcons::drawing(const QString &svg, int size)
{
    return svgPixmap(svg, size);
}

void WorkbenchIcons::files(QAction *newAction, QAction *openAction, QAction *saveAction)
{
    using namespace UiScale;
    onChanged(newAction, [=] {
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
}

void WorkbenchIcons::line(QAction *action, const char *path)
{
    icon(action, path);
}

void MainWindow::createAppearanceControls()
{
    using namespace UiScale;
    WorkbenchIcons::files(newAction, openAction, saveAction);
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
        workspaceEncodeButton->setIcon(symbol("M7 3H3v18h4M17 3h4v18h-4M7 8h3v3H7zM14 8h3v3h-3zM7 14h3v3H7zM14 14h3v3h-3z", size));
        workspaceStructureButton->setIcon(symbol("M12 2l9 5v10l-9 5-9-5V7zM3 7l9 5 9-5M12 12v10", size));
        selectModeButton->setIcon(symbol("M5 2l15 12-8 1-4 7z", size));
        insertModeButton->setIcon(symbol("M3 3h12v12H3zM12 18h10M17 13v10", size));
        dragModeButton->setIcon(symbol("M12 2v20M2 12h20M8 6l4-4 4 4M8 18l4 4 4-4M6 8l-4 4 4 4M18 8l4 4-4 4", size));
    });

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
    // Reset the default toolbar inset before Qt positions the fixed-width buttons.
    activity->setStyleSheet("QToolBar { padding: 0; spacing: 1px; }");
    activity->setMovable(false);
    activity->setFloatable(false);
    addToolBar(Qt::LeftToolBarArea, activity);
    // Only the most recently requested inspector overrides an automatic fold.
    // The other panels keep their preferences and reopen when space returns.
    const auto fitPanel = [this](QWidget *panel, bool opening) {
        if (opening) {
            // On a narrow canvas an explicitly requested inspector can take
            // ChatFCN's place without clearing this document's conversation.
            if (chatDock && !chatDock->isHidden() && !panel->property("hadSpace").toBool())
                chatAction->setChecked(false);
            for (auto *dock : {circuitSchematicDock, phaseCodecDock, layoutInfoDock, structure3DDock})
                if (dock != panel) dock->setProperty("forceCompact", false);
        }
        panelsNeedLayout = true;
        adaptWorkspace();
    };
    auto addPanel = [this, panels, activity, fitPanel](QString name, QString title, QWidget *widget,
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
            panelIcon(action, path);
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
            if (widget == structure3DDock && visible) structureRefresh->start(0);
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
        connect(action, &QAction::triggered, this, [key, name, widget, this, fitPanel](bool visible) {
            widget->setProperty("pinnedOpen", visible);
            widget->setProperty("forceCompact", visible && !widget->property("hadSpace").toBool());
            UiScale::settings().setValue(key, visible);
            if (widget == toolBox || qobject_cast<QDockWidget *>(widget)) fitPanel(widget, visible);
            for (auto *widget : QApplication::allWidgets()) {
                auto *editor = qobject_cast<MainWindow *>(widget);
                if (!editor || editor == this) continue;
                for (auto *other : editor->panelActions) {
                    if (other->data().toString() != name) continue;
                    auto *panel = other->property("panel").value<QWidget *>();
                    if (!visible) panel->setProperty("forceCompact", false);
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
    // The assistant belongs to this document, unlike shared panel preferences.
    chatAction = toolsMenu->addAction(QStringLiteral("ChatFCN"));
    chatAction->setObjectName("panel_chatfcn");
    chatAction->setCheckable(true);
    panelIcon(chatAction, "M5 3h14q2 0 2 2v10q0 2-2 2h-8l-6 4v-4q-2 0-2-2V5q0-2 2-2zM7 8h10M7 12h7");
    activity->addAction(chatAction);
    connect(chatAction, &QAction::toggled, this, &MainWindow::toggleChat);
    // Tools can open these panels directly, bypassing the activity bar.
    const auto reveal = [fitPanel](QDockWidget *dock) {
        if (!dock->widget() || dock->property("hadSpace").toBool()) return;
        dock->setProperty("forceCompact", true);
        fitPanel(dock, true);
    };
    connect(encodeClockPhasesAction, &QAction::triggered, this, [this, reveal] { reveal(phaseCodecDock); });
    connect(viewStructureAction, &QAction::triggered, this, [this, reveal] { reveal(structure3DDock); });
    connect(phaseCodec3DButton, &QToolButton::clicked, this, [this, reveal] { reveal(structure3DDock); });
    auto *space = new QWidget;
    space->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    activity->addWidget(space);
    auto *preferences = PreferencesDialog::addToEditMenu(this, editMenu, panelActions);
    panelIcon(preferences, "M3 6h4m5 0h9M3 12h10m5 0h3M3 18h4m5 0h9M7 4h5v4H7zM13 10h5v4h-5zM7 16h5v4H7z");
    activity->addAction(preferences);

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
    const auto refreshWorkspaceStyle = [this] {
        // Applying the application stylesheet can reset explicit control fonts
        // after a synchronous resize has already consumed the new zoom.
        if (isVisible() || workspaceWidth >= 0) adaptWorkspace(true);
        view->viewport()->update();
    };
    UiScale::onChanged(this, refreshWorkspaceStyle);
    UiScale::onLanguageChanged(this, [this, refreshWorkspaceStyle] {
        // Relabel the existing rows in place. Selecting a phase would edit the design.
        {
            const QSignalBlocker block(clockComboBox);
            for (int i = 0; i < clockComboBox->count(); ++i) {
                const int phase = clockComboBox->itemData(i).toInt();
                clockComboBox->setItemText(i, phase < 0 ? tr("Unassigned") : tr("Phase %1").arg(phase));
            }
        }
        for (auto *action : panelActions)
            action->setToolTip(tr("Show or hide %1").arg(action->text()));
        for (auto *action : {newAction, openAction, saveAction, saveAsAction, copyAction, cutAction,
                             pasteAction, deleteAction, undoAction, redoAction}) {
            const auto key = action->shortcut().toString(QKeySequence::NativeText);
            action->setToolTip(key.isEmpty() ? action->statusTip() : action->statusTip() + " (" + key + ")");
        }
        if (!verilogSourceFilePath.isEmpty()) {
            const auto title = tr("Verilog Source - %1").arg(QFileInfo(verilogSourceFilePath).fileName());
            verilogSourceDock->setWindowTitle(title);
            if (verilogSourceFloatWindow) verilogSourceFloatWindow->setWindowTitle(title);
        }
        if (!gateLevelMapping->circuitName.trimmed().isEmpty()) {
            const auto title = tr("Circuit Structure - %1").arg(gateLevelMapping->circuitName);
            circuitSchematicDock->setWindowTitle(title);
            if (circuitSchematicFloatWindow) circuitSchematicFloatWindow->setWindowTitle(title);
        }
        customStatusBar->setCanvasScale(view->transform().m11(), view->minimumCanvasScale());
        // Recompute compact toolbar labels and widths after the phase names have changed.
        refreshWorkspaceStyle();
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
    if (chatDock && !chatDock->isHidden()) {
        chatWidth = chatDock->width();
        // Do not persist an inspector fraction measured with a temporary
        // document-specific column taking up part of the window.
        return;
    }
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
    const int toolbarScale = controlScale(size(), scale);
    const QSize previousSize(workspaceWidth, workspaceHeight);
    const int previousToolbarScale = controlScale(previousSize, workspaceScale);
    const bool compact = compactControls(size(), scale);
    const bool rescaled = refreshStyle || zoom != workspaceZoom || scale != workspaceScale
                          || toolbarScale != previousToolbarScale || compact != compactControls(previousSize, workspaceScale);
    const int previousToolbarRoom = workspaceWidth * 100 / qMax(80, previousToolbarScale);
    workspaceWidth = width();
    workspaceHeight = height();
    workspaceZoom = zoom;
    workspaceScale = scale;
    const auto px = [scale](int value) { return UiScale::px(value, scale); };
    // The library is a compact palette. Its repeated tiles should not take
    // the same share of the canvas as the main toolbar at large window zoom.
    const int libraryScale = qMin(toolbarScale, 110);
    const auto tile = [libraryScale](int value) { return UiScale::px(value, libraryScale); };
    if (rescaled) {
        auto *activity = findChild<QToolBar *>("activityBar");
        if (activity) static_cast<ActivityBar *>(activity)->setControlScale(toolbarScale, compact);
        for (auto *button : buttonGroup->buttons()) {
            const int side = qMax(16, tile(22));
            button->setIconSize(QSize(side, side));
        }
        for (auto *button : clockSchemeGroup->buttons()) {
            button->setIconSize(QSize(tile(39), tile(39)));
        }
        // Give each site in a 5 × 5 tile the same whole-pixel pitch.
        const int tileSide = 5 * qBound(6, tile(9), 10);
        for (auto *button : tileGroup->buttons())
            button->setIconSize(QSize(tileSide, tileSide));
        const int rotateSide = qMax(14, tile(16));
        tileRotate->setIconSize(QSize(rotateSide, rotateSide));
        tileRotate->setIcon(symbol("M20 4v6h-6M20 10a8.5 8.5 0 1 0-2 8", rotateSide));
        splitter->setHandleWidth(qMax(4, px(5)));
        verilogSourceDock->setMinimumWidth(px(160));
        auto *zoomButton = customStatusBar->findChild<QToolButton *>("windowZoom");
        zoomButton->setToolTip(scale < zoom
            ? tr("Window zoom %1% · Adapted to %2% for this window. Click to reset.").arg(zoom).arg(scale)
            : tr("Reset interface zoom to 100%"));
    }
    // Control spacing can shrink farther than the text on very small screens.
    const int toolbarRoom = width() * 100 / qMax(toolbarScale, 80);
    // At very small logical resolutions leave the commands and shortcuts
    // in their menus. Keep the placement and clock tools inline.
    const bool minimal = width() < 480;
    const bool minimalChanged = minimal != (previousSize.width() < 480);
    if (rescaled || minimalChanged) {
        // On very small logical displays even a single inspector has to
        // share its width with the canvas and activity bar.
        const auto compactDock = minimal ? QStringLiteral(
            "QToolButton { padding: 1px 0; min-height: 16px; }"
            "QComboBox { min-height: 16px; padding: 1px 3px; }") : QString();
        for (auto *dock : {phaseCodecDock, structure3DDock, circuitSchematicDock})
            if (dock->styleSheet() != compactDock) dock->setStyleSheet(compactDock);
        phaseCodecTable->setMinimumHeight(minimal ? 28 : 0);
        phaseCodec3DButton->setText(minimal ? QStringLiteral("3D") : tr("3D View"));
    }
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
    const bool dense = toolbarRoom < 900 || width() < 800;
    const bool narrow = width() < 560;
    const bool shortLayer = width() < 720;
    const bool toolbarChanged = minimalChanged || shortLayer != layerComboBox->property("shortLayer").toBool()
                             || narrow != (previousSize.width() < 560)
                             || dense != (previousToolbarRoom < 900 || previousSize.width() < 800);
    if (rescaled || toolbarChanged) {
        const auto px = [toolbarScale](int value) { return UiScale::px(value, toolbarScale); };
        const int side = dense ? qBound(16, px(20), 18) : qMax(18, px(compact ? 22 : toolIconSize));
        workspaceTool->setIconSize(QSize(side, side));
        for (auto *button : {selectModeButton, insertModeButton, dragModeButton,
                             workspaceEncodeButton, workspaceStructureButton})
            button->setIconSize(QSize(side, side));
        for (auto *action : workspaceTool->actions())
            if (action->isSeparator()) action->setVisible(!dense);
        // The read-only field should still fit the translated main layer name.
        const QFontMetrics metrics(UiScale::workspaceFont(toolbarScale));
        layerComboBox->setProperty("shortLayer", shortLayer);
        if (layerComboBox->GetSelItemText() == "Main Cell Layer")
            layerComboBox->lineEdit()->setText(shortLayer ? tr("Main") : tr("Main Cell Layer"));
        const int layerWidth = metrics.horizontalAdvance(shortLayer ? tr("Main") : tr("Main Cell Layer")) + px(38);
        layerComboBox->setMinimumWidth(qMin(px(126), layerWidth));
        layerComboBox->setMaximumWidth(dense ? layerWidth : px(compact ? 156 : 178));
        // At reduced zoom the style still reserves space for the phase
        // swatch. Keep the last digit clear of the drop-down arrow.
        const int swatch = qMax(12, px(14));
        clockComboBox->setIconSize(QSize(swatch, swatch));
        const int clockWidth = metrics.horizontalAdvance(clockComboBox->itemText(0)) + swatch + px(25) + 12;
        clockComboBox->setMinimumWidth(clockWidth);
        clockComboBox->setMaximumWidth(qMax(clockWidth, px(dense ? 100 : compact ? 114 : 136)));
        auto sheet = compact ? UiScale::style(
            "QToolBar { spacing: 1px; padding: 1px; }"
            "QToolBar QToolButton { padding: 0; }"
            "QToolBar QCheckBox#workspaceIoContractCheckBox { padding: 0 2px; }"
            "QToolBar QToolButton#clockZoneButton { padding: 0 15px 0 2px; }"
            "QToolBar QToolButton#clockZoneButton::menu-button { width: 14px; }"
            "QToolBar QToolButton#primaryAlgorithmButton { padding: 2px 14px 2px 6px; }"
            "QToolBar QToolButton#primaryAlgorithmButton::menu-button { width: 16px; }"
            "QToolBar QComboBox::drop-down { width: 18px; }"
            "QToolBar QToolButton, QToolBar QComboBox { min-height: 18px; }"
            "QToolBar QComboBox { padding: 2px 3px; }", toolbarScale) : QString();
        if (narrow) {
            // At 480 logical pixels keep Undo, the layer controls and all
            // three utilities on the same row. Preserve the icon sizes.
            sheet += QStringLiteral(
                "QToolBar { spacing: 0; padding: 1px 0; }"
                "QToolBar QToolButton { border-left: 0; border-right: 0; }"
                "QToolBar QCheckBox#workspaceIoContractCheckBox { padding: 0; spacing: 2px; }");
        }
        if (workspaceTool->styleSheet() != sheet) workspaceTool->setStyleSheet(sheet);
    }
    // Set fonts after stylesheets, since polishing a new tab can restore
    // the application's full-size font on tool buttons and combo boxes.
    if (rescaled || toolbarChanged) {
        const auto text = UiScale::workspaceFont(scale);
        const auto toolText = UiScale::workspaceFont(toolbarScale);
        const auto tileText = UiScale::libraryFont(scale);
        const auto statusText = UiScale::statusFont(scale);
        setFont(text);
        view->setFont(UiScale::uiFont(scale));
        toolBox->setFont(toolText);
        workspaceTool->setFont(toolText);
        customStatusBar->setFont(statusText);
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
            if (control->window() != window()) continue;
            if (customStatusBar->isAncestorOf(control)) {
                control->setFont(statusText);
                continue;
            }
            if (tilePage && tilePage->isAncestorOf(control)) {
                control->setFont(tileText);
                continue;
            }
            if (qobject_cast<QAbstractButton *>(control) || qobject_cast<QLabel *>(control)
                || qobject_cast<QComboBox *>(control) || qobject_cast<QLineEdit *>(control)
                || qobject_cast<QTabBar *>(control) || qobject_cast<QAbstractItemView *>(control)) {
                control->setFont(workspaceTool->isAncestorOf(control) || toolBox->isAncestorOf(control)
                                     ? toolText : text);
                if (auto *combo = qobject_cast<QComboBox *>(control))
                    combo->view()->setFont(control->font());
            }
        }
        // LibraryTile includes 3 px above and below the icon and label.
        // At high zoom the application stylesheet increases that padding.
        const int extraPadding = 2 * qMax(0, UiScale::px(3) - 3);
        for (auto *button : tileGroup->buttons())
            button->setMinimumHeight(button->sizeHint().height() + extraPadding);
        // A rotation should never widen the palette after the first click.
        const auto angle = tileRotate->fontMetrics();
        tileRotate->setMinimumWidth(tileRotate->sizeHint().width()
                                    + angle.horizontalAdvance(QStringLiteral("270°"))
                                    - angle.horizontalAdvance(tileRotate->text()));
        resizePhaseTable();
        if (auto *code = qobject_cast<VerilogSourceEditor *>(verilogSourceEditor))
            code->setWorkspaceScale(scale);
    }
    // The palette's two columns depend on the current font and icon sizes.
    arrangePanels(scale, rescaled);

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
    // Keep all three utilities directly accessible. Shorten captions first,
    // then use glyphs with the same tooltips and accessible names.
    placeRouteButton->setText(tr("Place && Route"));
    ioContractionCheckBox->setText(tr("Shorten I/O"));
    workspaceEncodeButton->setText(encodeClockPhasesAction->text());
    workspaceStructureButton->setText(viewStructureAction->iconText());
    labels({selectModeButton, insertModeButton, dragModeButton, grid, zones}, !dense);
    labels({workspaceEncodeButton, workspaceStructureButton}, true);
    if (!fits()) {
        workspaceEncodeButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        workspaceStructureButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    }
    if (!dense && !fits()) labels({grid, zones}, false);
    if (!fits()) {
        workspaceEncodeButton->setText(tr("Phase Codes"));
        workspaceStructureButton->setText(QStringLiteral("3D"));
    }
    if (!dense && !fits()) labels({selectModeButton, insertModeButton, dragModeButton}, false);
    if (!fits()) labels({workspaceEncodeButton, workspaceStructureButton}, false);
    if (!fits()) ioContractionCheckBox->setText(QStringLiteral("I/O"));
    if (!fits()) placeRouteButton->setText(tr("P&&R"));
}
