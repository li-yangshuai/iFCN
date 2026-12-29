#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/chatfcn/ChatPanel.h"
#include "ui/UiScale.h"
#include "ui/widgets/CircuitSchematicView.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabBar>
#include <QTimer>

void MainWindow::toggleChat(bool visible)
{
    if (visible && !chatDock) {
        auto *panel = chatfcn::ChatPanel::createDock(this, chatAction, chatDock);
        connect(this, &MainWindow::documentReplaced, panel, &chatfcn::ChatPanel::resetDocument);
        connect(panel, &chatfcn::ChatPanel::draftRequested, this, [this](const QString &source) {
            if (source.trimmed().isEmpty()) return;
            MainWindow *draft = nullptr;
            if (tabHost) {
                draft = tabHost->openVerilogSourceInNewTab(source, {});
            } else {
                draft = new MainWindow;
                draft->setAttribute(Qt::WA_DeleteOnClose);
                draft->disableStartupRestore();
                draft->setVerilogSourceContent(source);
                draft->show();
            }
            draft->verilogSourceEditor->document()->setModified(true);
            draft->verilogSourceDock->setProperty("pinnedOpen", true);
            draft->verilogSourceDock->show();
            draft->verilogSourceEditor->setFocus();
        });
        connect(panel, &chatfcn::ChatPanel::layoutRequested, this, [this](const QString &path) {
            const QFileInfo file(path);
            if (!file.isFile() || file.suffix().compare("ifcn", Qt::CaseInsensitive)) return;
            if (tabHost) {
                tabHost->openFileInNewTab(path, true);
            } else {
                auto *candidate = new MainWindow;
                candidate->setAttribute(Qt::WA_DeleteOnClose);
                candidate->disableStartupRestore();
                candidate->mapIfcnFile(path);
                candidate->show();
            }
        });
        // Keep the vertically split inspectors together in the adjacent column.
        addDockWidget(Qt::RightDockWidgetArea, chatDock, Qt::Horizontal);
    }
    if (!chatDock) return;
    if (visible) {
        for (auto *dock : {circuitSchematicDock, phaseCodecDock, layoutInfoDock, structure3DDock})
            dock->setProperty("forceCompact", false);
    } else if (QApplication::focusWidget() && chatDock->isAncestorOf(QApplication::focusWidget())) {
        view->setFocus();
    }
    chatDock->setVisible(visible);
    panelsNeedLayout = true;
    adaptWorkspace();
    if (visible) {
        auto *prompt = chatDock->findChild<QPlainTextEdit *>("chatPrompt");
        if (prompt && prompt->isVisible()) prompt->setFocus();
    }
}

void MainWindow::setupWorkspace()
{
    loadPanelSizes();
    connect(view, &QCADView::manualRequested, this, &MainWindow::enterManualDesign);
    connect(view, &QCADView::importRequested, this, [this] {
        openLayoutFilePath(QFileDialog::getOpenFileName(this, tr("Import Verilog"),
            QDir::currentPath(), tr("Verilog source (*.v *.sv)")));
    });
    connect(view, &QCADView::recentRequested, this, [this](const QString &path) {
        if (!QFileInfo(path).isFile()) {
            view->refreshRecentDesigns();
            printToStatusBar(tr("File no longer available: %1").arg(path));
            return;
        }
        openLayoutFilePath(path);
    });
    connect(view, &QCADView::canvasEmptyChanged, this, &MainWindow::refreshWorkspace);
    connect(toggleCellGridAction, &QAction::toggled, this, [this](bool on) {
        if (on && workspace == Workspace::Welcome) {
            manualCanvas = true;
            refreshWorkspace();
        }
    });

    auto *preview = new QTimer(this);
    preview->setSingleShot(true);
    preview->setInterval(280);
    connect(preview, &QTimer::timeout, this, &MainWindow::updateSourcePreview);
    connect(verilogSourceEditor, &QPlainTextEdit::textChanged, this, [this, preview] {
        refreshWorkspace();
        if (workspace == Workspace::Source && !layoutPreviewActive) preview->start();
    });
    // The submitted input may be an unsaved editor snapshot, an external file
    // or the synthesized D/Q netlist in a short-lived solver directory.
    connect(verilogHandler, &VerilogHandler::layoutInputReady, this,
            [this, preview](const QString &path, bool registerCut) {
        preview->stop();
        layoutPreviewActive = true;
        QFile file(path);
        pendingLogic = {};
        if (file.open(QIODevice::ReadOnly) && file.size() <= 1024 * 1024)
            pendingLogic = {QString::fromUtf8(file.readAll()), registerCut};
        schematicTabs->setTabEnabled(1, false);
        showLogicPreview(pendingLogic, true);
    });
    connect(verilogHandler, &VerilogHandler::operationFinished, this, [this] {
        layoutPreviewActive = false;
        pendingLogic = {};
    });
    connect(verilogHandler, &VerilogHandler::operationFailed, this, [this] {
        if (!layoutPreviewActive) return;
        layoutPreviewActive = false;
        pendingLogic = {};
        if (!gateLevelMapping->nodes.isEmpty()) {
            schematicTabs->setTabEnabled(1, true);
            showLogicPreview(mappedLogic, true);
        } else if (workspace == Workspace::Source) {
            updateSourcePreview();
        } else {
            showLogicPreview({}, false);
        }
    });

    connect(view, &QCADView::canvasScaleChanged, this, [this](qreal scale) {
        customStatusBar->setCanvasScale(scale, view->minimumCanvasScale());
    });
    connect(customStatusBar, &CustomStatusBar::canvasScaleRequested, this, [this](qreal scale) {
        view->setCanvasScale(scale, view->viewport()->rect().center());
    });
    auto *fit = viewMenu->addAction(tr("Fit Layout"));
    fit->setObjectName("fitLayout");
    fit->setShortcut(QKeySequence("Ctrl+Shift+F"));
    fit->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(fit);
    connect(fit, &QAction::triggered, this, [this] { centerViewOnItems(); });
    connect(customStatusBar, &CustomStatusBar::fitRequested, fit, &QAction::trigger);
    auto *reset = viewMenu->addAction(tr("Reset Workspace Layout"));
    reset->setObjectName("resetWorkspace");
    connect(reset, &QAction::triggered, this, [] {
        UiScale::settings().remove("workspace");
        UiScale::settings().remove("panels");
        for (auto *widget : QApplication::allWidgets())
            if (auto *editor = qobject_cast<MainWindow *>(widget)) editor->resetWorkspace();
    });
    for (auto *dock : {verilogSourceDock, circuitSchematicDock, phaseCodecDock, layoutInfoDock, structure3DDock}) {
        auto *title = dock->widget()->findChild<QWidget *>("panelTitle");
        title->setToolTip(tr("Double-click to maximize or restore this panel"));
        title->setProperty("dock", QVariant::fromValue(dock));
        title->installEventFilter(this);
    }
    refreshWorkspace();
}

void MainWindow::enterManualDesign()
{
    manualCanvas = true;
    toolBox->setCurrentIndex(0);
    if (auto *normal = buttonGroup->button(int(CellType::NormalCell)))
        normal->click();
    insertModeButton->setChecked(true);
    refreshWorkspace();
    view->setFocus();
}

void MainWindow::refreshWorkspace()
{
    if (panelActions.isEmpty()) return;
    const bool source = !verilogSourceFilePath.isEmpty() || !verilogSourceEditor->document()->isEmpty();
    const bool mapped = !gateLevelMapping->nodes.isEmpty();
    const auto next = mapped ? Workspace::Mapped
        : !view->isEmptyStateVisible() || manualCanvas || !curFile.isEmpty() ? Workspace::Manual
        : source ? Workspace::Source : Workspace::Welcome;
    if (next != workspace) {
        if (sourcePreview && !mapped && !layoutPreviewActive) {
            logicSchematicView->clearCircuit();
            sourcePreview = false;
            circuitSchematicDock->setWindowTitle(tr("Circuit Structure"));
        }
        workspace = next;
        if (workspace == Workspace::Manual) manualCanvas = true;
        panelsNeedLayout = true;
    }
    const bool canvas = workspace == Workspace::Manual || workspace == Workspace::Mapped;
    // A gate overview has no editable QCA layers. Keep navigation and the
    // Verilog editor available without offering a blank device for export.
    const bool preview = isGatePreview();
    insertModeButton->setEnabled(!preview);
    toolBox->setEnabled(!preview);
    generateCellLevelLayoutGraph->setEnabled(!preview);
    if (preview && (currentMode == EditMode::Insert || currentMode == EditMode::ClockScheme))
        dragModeButton->setChecked(true);
    view->setSourceReady(workspace == Workspace::Source);
    view->setStartPanelEnabled(!canvas && currentMode == EditMode::Select && placeRouteButton->isEnabled());
    customStatusBar->showCanvasControls(canvas);
    if (auto *fit = viewMenu->findChild<QAction *>("fitLayout")) fit->setEnabled(canvas);
    if (isVisible()) adaptWorkspace();
}

void MainWindow::updateSourcePreview()
{
    if (layoutPreviewActive || workspace != Workspace::Source || !gateLevelMapping->nodes.isEmpty()) return;
    const bool small = verilogSourceEditor->document()->characterCount() <= 65537;
    showLogicPreview({small ? verilogSourceContent() : QString(), false}, false);
}

void MainWindow::showLogicPreview(const LogicInput &input, bool submitted)
{
    schematicTabs->setTabText(0, input.registerCut ? tr("Logic (D/Q)") : tr("Logic"));
    schematicTabs->setTabToolTip(0, input.registerCut
        ? tr("Show the logic between register outputs (Q) and inputs (D).")
        : tr("Show the parsed circuit from inputs on the left to outputs on the right."));
    const bool available = !input.text.isEmpty() && logicSchematicView->previewSource(input.text, submitted);
    if (!available) logicSchematicView->clearCircuit();
    const bool changed = sourcePreview != available;
    sourcePreview = available;
    if (!changed && !submitted) return;
    panelsNeedLayout = true;
    if (isVisible()) adaptWorkspace();
}

void MainWindow::loadPanelSizes()
{
    auto &settings = UiScale::settings();
    inspectorFraction = qBound(0.12, settings.value("workspace/right", 0.24).toDouble(), 0.65);
    inspectorTopFraction = qBound(0.0, settings.value("workspace/top", 0).toDouble(), 0.9);
    libraryWidth = qBound(0, settings.value("workspace/library", 0).toInt(), 640);
    sourceFraction = qBound(0.12, settings.value("workspace/source", 0.40).toDouble(), 0.88);
}

void MainWindow::resetWorkspace()
{
    chatAction->setChecked(false);
    chatWidth = 0;
    loadPanelSizes();
    for (auto *panel : panelActions) {
        auto *widget = panel->property("panel").value<QWidget *>();
        const bool visible = panel->property("defaultVisible").toBool();
        if (auto *dock = qobject_cast<QDockWidget *>(widget)) {
            if (!dock->widget()) {
                if (dock == verilogSourceDock) restoreDockContent(dock, &verilogSourceFloatWindow);
                if (dock == circuitSchematicDock) restoreDockContent(dock, &circuitSchematicFloatWindow);
                if (dock == layoutInfoDock) restoreDockContent(dock, &layoutInfoFloatWindow);
                if (dock == phaseCodecDock) restoreDockContent(dock, &phaseCodecFloatWindow);
                if (dock == structure3DDock) restoreDockContent(dock, &structure3DFloatWindow);
            }
        }
        widget->setProperty("pinnedOpen", false);
        widget->setProperty("forceCompact", false);
        widget->setProperty("autoFolded", false);
        panel->setChecked(visible);
        widget->setVisible(visible);
    }
    lastInspectorTab = nullptr;
    panelsNeedLayout = true;
    adaptWorkspace(true);
    if (!layoutInfoDock->isHidden()) layoutInfoDock->raise();
}

void MainWindow::togglePanelSize(QDockWidget *dock, QDialog **floating)
{
    if (!*floating) {
        floatDockContent(dock, floating, dock->windowTitle(), dock->size());
        if (!*floating) return;
        (*floating)->setProperty("maximizedFromDock", true);
        (*floating)->showMaximized();
    } else if ((*floating)->property("maximizedFromDock").toBool()) {
        restoreDockContent(dock, floating);
    } else if ((*floating)->isMaximized()) {
        (*floating)->showNormal();
    } else {
        (*floating)->showMaximized();
    }
}

QDockWidget *MainWindow::visibleInspectorTab() const
{
    for (auto *dock : {layoutInfoDock, phaseCodecDock, structure3DDock})
        if (!dock->visibleRegion().isEmpty()) return dock;
    return nullptr;
}

void MainWindow::arrangePanels(int scale, bool rescaled)
{
    const bool chat = chatDock && !chatDock->isHidden();
    const int requested = chatWidth ? chatWidth : qBound(380, UiScale::px(410, scale), 460);
    const int chatSize = chat ? qBound(300, requested, qMax(300, width() - 330)) : 0;
    const int usable = width() - chatSize;
    const int room = usable * 100 / qMax(80, scale);
    // The file tabs now occupy the top of the view inside this editor.
    const int available = height() - view->viewport()->geometry().top();
    const int heightRoom = available * 100 / qMax(80, scale);
    const bool design = workspace == Workspace::Welcome || workspace == Workspace::Manual;
    const bool mapped = workspace == Workspace::Mapped;
    const bool source = workspace == Workspace::Source;
    const bool inspectorRoom = room >= 900 && usable >= 900 && heightRoom >= 385 && available >= 390;
    const bool showCircuit = inspectorRoom && (design || mapped || (source && sourcePreview &&
        (layoutPreviewActive || verilogSourceDock->isHidden() || room >= 1060)));
    const bool showInfo = inspectorRoom && (mapped || design);
    // At a fit scale below 20%, a 20-unit cell occupies less than four
    // pixels. Keep the palette available on demand and bring it back for
    // insertion. Measure the editor, not the viewport changed by folding.
    const auto bounds = scene->fastRenderBounds();
    const bool largeMap = mapped && (isGatePreview() || bounds.width() > 5 * usable || bounds.height() > 5 * height());
    const bool showLibrary = (design && room >= 560) ||
        (mapped && ((room >= 1150 && !largeMap) || (currentMode == EditMode::Insert && room >= 750)));
    const bool showSource = source || (design && room >= 1000 && usable >= 960)
        || (mapped && !verilogSourceEditor->document()->isEmpty() && room >= 1550);

    // Automatic folds never write preferences. An explicit click can show a
    // panel on a small screen until the next change of size band.
    const auto display = [](QWidget *widget, bool relevant, bool space, bool fits = true) {
        auto *action = widget->property("panelAction").value<QAction *>();
        if (!action) return false;
        if (auto *dock = qobject_cast<QDockWidget *>(widget))
            if (!dock->widget()) return false;
        if (space) widget->setProperty("forceCompact", false);
        widget->setProperty("hadSpace", space);
        const bool wanted = UiScale::settings().value("panels/" + action->data().toString(),
                                                       action->property("defaultVisible")).toBool();
        const bool pinned = space && widget->property("pinnedOpen").toBool();
        const bool show = fits && (widget->property("forceCompact").toBool() ||
                                   (wanted && (relevant || pinned)));
        widget->setProperty("autoFolded", wanted && !show);
        if (show == !widget->isHidden()) return false;
        QSignalBlocker blocker(action);
        widget->setVisible(show);
        action->setChecked(show);
        return true;
    };
    // A manually opened inspector needs room for its tools and the canvas.
    // Let it temporarily take the left panels' space on very narrow windows.
    bool leftFits = !chat || usable >= 330;
    if (!inspectorRoom) {
        for (auto *dock : {circuitSchematicDock, phaseCodecDock, layoutInfoDock, structure3DDock}) {
            if (!dock->widget() || !dock->property("forceCompact").toBool()) continue;
            const int canvas = qMax(view->minimumWidth(), UiScale::px(160, scale));
            int reserve = centralWidget->x() + canvas + 3 * splitter->handleWidth();
            if (showLibrary || toolBox->property("pinnedOpen").toBool())
                reserve += toolBox->minimumWidth();
            if (showSource || verilogSourceDock->property("pinnedOpen").toBool())
                reserve += verilogSourceDock->minimumWidth();
            leftFits = usable >= dock->minimumSizeHint().width() + reserve;
            break;
        }
    }
    const bool libraryChanged = display(toolBox, showLibrary, room >= (design ? 590 : 800), leftFits);
    const bool sourceChanged = display(verilogSourceDock, showSource,
                                       (source || room >= 590) && (!chat || leftFits), leftFits);
    // Recompute the splitter minimum before sizing the inspector. Otherwise
    // a folded palette can still push the right dock outside a narrow window.
    if (libraryChanged || sourceChanged) splitter->refresh();
    if (auto *active = visibleInspectorTab()) lastInspectorTab = active;
    display(circuitSchematicDock, showCircuit, inspectorRoom);
    const bool phaseChanged = display(phaseCodecDock, showInfo, inspectorRoom);
    const bool structureChanged = display(structure3DDock, showInfo, inspectorRoom);
    const bool infoChanged = display(layoutInfoDock, showInfo, inspectorRoom);
    if (phaseChanged || infoChanged || structureChanged) {
        auto *bottom = lastInspectorTab && !lastInspectorTab->isHidden() ? lastInspectorTab : layoutInfoDock;
        if (!bottom->isHidden()) bottom->raise();
    }

    const auto px = [scale](int value) { return UiScale::px(value, scale); };
    const int reserved = source ? 710 : 560;
    const int inspector = qBound(px(245), qRound(usable * inspectorFraction),
                                 qMax(px(245), usable - px(reserved)));
    QList<QDockWidget *> columns;
    QList<int> sizes;
    for (auto *dock : {circuitSchematicDock, layoutInfoDock, phaseCodecDock, structure3DDock}) {
        if (!dock->isHidden()) {
            columns << dock;
            sizes << inspector;
            break;
        }
    }
    if (chat) {
        columns << chatDock;
        sizes << chatSize;
    }
    if (!columns.isEmpty()) resizeDocks(columns, sizes, Qt::Horizontal);
    const bool layoutPanels = rescaled || panelsNeedLayout || libraryChanged || sourceChanged;
    if (layoutPanels || !toolBox->isHidden()) {
        const int tileScale = qMin(110, scale);
        // Size all pages together so switching between palettes
        // never resizes the canvas. Each column fits its own longest label.
        int twoColumns = 0;
        int pairedWidth = 0;
        for (int i = 0; i < toolBox->count(); ++i) {
            auto *page = qobject_cast<QScrollArea *>(toolBox->widget(i));
            const auto *layout = page->widget()->layout();
            const auto grid = layout->sizeHint();
            // Scroll the entire tile page before squeezing the rotation row.
            if (page == tilePage && layoutPanels) page->widget()->setMinimumHeight(grid.height());
            const bool scrolls = grid.height() + toolBox->tabBar()->sizeHint().height() > splitter->height();
            const int scrollWidth = scrolls ? page->verticalScrollBar()->sizeHint().width() : 0;
            twoColumns = qMax(twoColumns, grid.width() + scrollWidth);
            // Balance the cell pairs without imposing a wider minimum on a resized palette.
            if (i == 0 && !libraryWidth) {
                int widest = 0;
                for (auto *button : buttonGroup->buttons())
                    widest = qMax(widest, button->sizeHint().width());
                const auto margins = layout->contentsMargins();
                pairedWidth = 2 * widest + margins.left() + margins.right() + layout->spacing() + scrollWidth;
            }
        }
        const auto metrics = toolBox->tabBar()->fontMetrics();
        const int tabs = metrics.horizontalAdvance(tr("Cells")) + metrics.horizontalAdvance(tr("Tiles"))
                         + metrics.horizontalAdvance(tr("Clocks")) + 30;
        twoColumns = qMax(twoColumns, tabs);
        // A height-only resize can add or remove a vertical scrollbar.
        if (!layoutPanels && twoColumns == toolBox->minimumWidth()) return;
        toolBox->setMinimumWidth(twoColumns);
        const int target = libraryWidth ? UiScale::px(libraryWidth, tileScale)
                                        : qMax(twoColumns, qMin(pairedWidth, UiScale::px(160, tileScale)));
        const int library = qMin(target, qRound(usable * 0.28));
        const int sourcePart = qRound(1000 * sourceFraction);
        splitter->setSizes({library, sourcePart, 1000 - sourcePart});
    }
    panelsNeedLayout = false;
}
