#include "WorkspaceMenu.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/WindowMenuBar.h"
#include "ui/view/QCADView.h"
#include "ui/widgets/CircuitSchematicView.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFontInfo>
#include <QGraphicsScene>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMenu>
#include <QMenuBar>
#include <QLineEdit>
#include <QProcess>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QSysInfo>
#include <QTabBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>
#include <cassert>

namespace {
void checkWindowControls(TabbedMainWindow &host)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
    host.resize(1280, 750);
    QApplication::processEvents();
    auto *bar = host.menuBar();
    auto *controls = bar->cornerWidget(Qt::TopRightCorner);
    assert(WindowMenuBar::needsNativeFrame("xcb", "6.6.87.1-microsoft-standard-WSL2"));
    assert(!WindowMenuBar::needsNativeFrame("wayland", "6.6.87.1-microsoft-standard-WSL2"));
    assert(!WindowMenuBar::needsNativeFrame("offscreen", "6.6.87.1-microsoft-standard-WSL2"));
    assert(!WindowMenuBar::needsNativeFrame("xcb", "6.8.0-generic"));
    if (WindowMenuBar::needsNativeFrame(QGuiApplication::platformName(), QSysInfo::kernelVersion())) {
        assert(!(host.windowFlags() & Qt::FramelessWindowHint) && !controls);
        assert(!bar->actions().isEmpty());
        host.showMaximized();
        QApplication::processEvents();
        host.showNormal();
        QApplication::processEvents();
        host.close();
        return;
    }
    assert((host.windowFlags() & Qt::FramelessWindowHint) && controls && controls->isVisible());
    assert(bar->y() == 0 && bar->actionGeometry(bar->actions().last()).right() < controls->x());
    auto *minimize = controls->findChild<QAbstractButton *>("windowMinimize");
    auto *maximize = controls->findChild<QAbstractButton *>("windowMaximize");
    auto *close = controls->findChild<QAbstractButton *>("windowClose");
    assert(minimize && maximize && close);
    const QPoint caption = bar->rect().center();
    assert(!bar->actionAt(caption));
    QMouseEvent twice(QEvent::MouseButtonDblClick, caption, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &twice);
    QApplication::processEvents();
    assert(host.isMaximized() && maximize->toolTip() == "Restore");
    maximize->click();
    QApplication::processEvents();
    assert(!host.isMaximized() && maximize->toolTip() == "Maximize");
    // Qt's offscreen plugin refuses to resize a maximized native window.
    // Exercise the actual WSLg sequence separately: size first, move later.
    const QRect screen(0, 0, 1920, 1080);
    assert(!WindowMenuBar::needsMaximizedCorrection({96, 65, 1920, 1020}, screen));
    assert(!WindowMenuBar::needsMaximizedCorrection({0, 0, 1920, 1020}, screen));
    assert(WindowMenuBar::needsMaximizedCorrection({0, 0, 2560, 1528}, screen));
    if (QApplication::platformName() == "offscreen") {
        const auto normal = host.geometry();
        auto *surface = host.windowHandle();
        const auto work = surface->screen()->availableGeometry();
        for (int attempt = 0; attempt < 2; ++attempt) {
            maximize->click();
            QApplication::processEvents();
            // Simulate a compositor handing back the old external monitor's
            // width after a change to a smaller laptop screen.
            surface->setGeometry(work.adjusted(0, 0, work.width(), 400));
            for (int i = 0; i < 4; ++i) QApplication::processEvents();
            assert(host.isMaximized() && !host.isFullScreen());
            assert(work.contains(host.geometry()));
            assert(work.contains(maximize->mapToGlobal(maximize->rect().center())));
            maximize->click();
            QApplication::processEvents();
            assert(!host.isMaximized() && host.geometry() == normal);
        }
    }
    minimize->click();
    assert(host.isMinimized());
    host.showNormal();
    QApplication::processEvents();
    // Exercise the fallback used when a compositor cannot move/resize the frame.
    if (QApplication::platformName() == "offscreen") {
        const auto drag = [](QWidget *target, QPoint start, QPoint delta) {
            const auto point = target->mapToGlobal(start);
            QMouseEvent down(QEvent::MouseButtonPress, start, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(target, &down);
            QMouseEvent move(QEvent::MouseMove, start + delta, point + delta, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(target, &move);
            QMouseEvent up(QEvent::MouseButtonRelease, start, point + delta, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(target, &up);
            QApplication::processEvents();
        };
        const QRect before = host.geometry();
        drag(bar, bar->rect().center(), {20, 15});
        assert(host.pos() == before.topLeft() + QPoint(20, 15));
        auto *corner = host.childAt(host.rect().bottomRight() - QPoint(2, 2));
        assert(corner && corner->cursor().shape() == Qt::SizeFDiagCursor);
        drag(corner, corner->rect().center(), {40, 30});
        assert(host.size() == before.size() + QSize(40, 30));
    }
    close->click();
    assert(!host.isVisible());
#else
    Q_UNUSED(host)
#endif
}

void checkFonts(const TabbedMainWindow &host, const MainWindow *editor)
{
    const auto ui = QApplication::font();
    assert(ui.styleHint() == QFont::SansSerif && !QFontInfo(ui).fixedPitch());
    assert(ui.pixelSize() == UiScale::uiFont().pixelSize());
#ifdef Q_OS_WIN
    assert(ui.families().first() == "Segoe UI" && ui.families().contains("Microsoft YaHei UI"));
#endif
    assert(QFontInfo(host.menuBar()->font()).family() == QFontInfo(ui).family());
    assert(QFontInfo(editor->selectModeButton->font()).family() == QFontInfo(ui).family());
    const auto code = editor->verilogSourceEditor->font();
    assert(QFontInfo(code).fixedPitch());
    assert(QFontInfo(editor->verilogSourceEditor->document()->defaultFont()).fixedPitch());
    const QFontMetrics metrics(code);
    assert(metrics.horizontalAdvance("iiii") == metrics.horizontalAdvance("WWWW"));
}

void checkMenuAccess(TabbedMainWindow &host, MainWindow *editor)
{
    assert(workspaceMenus(host.menuBar()) == editor->menuBar()->actions());
}

void checkInlineUtilities(QToolBar *bar)
{
    assert(bar && !bar->findChild<QToolButton *>("moreLayoutTools"));
    for (const auto *name : {"workspaceIoContractCheckBox", "workspaceEncodeButton",
                            "workspaceStructureButton"}) {
        const auto *button = bar->findChild<QAbstractButton *>(name);
        if (!button || !button->isVisible() || button->size().isEmpty() ||
            !bar->rect().contains(QRect(button->mapTo(bar, QPoint()), button->size())))
            qFatal("%s is missing or clipped at toolbar width %d", name, bar->width());
        assert(!button->toolTip().isEmpty());
    }
}

// Exercise Preferences across three real processes sharing one settings file.
int languageSession(TabbedMainWindow &host, MainWindow *editor, QString expected, QString next)
{
    const bool chinese = expected == "zh_CN";
    assert(UiScale::language() == expected);
    const bool firstRun = !chinese && next == "zh_CN";
    assert(UiScale::libraryFontSize() == (firstRun ? 10 : chinese ? 15 : 11));
    checkMenuAccess(host, editor);
    host.resize(1280, 730);
    QApplication::processEvents();
    assert(host.menuBar()->actions().first()->text() == (chinese ? QStringLiteral("文件(&F)") : QStringLiteral("&File")));
    const QString routeTitle = chinese ? QStringLiteral("布局布线") : QStringLiteral("Place && Route");
    assert(editor->placeRouteButton->menu()->title() == routeTitle);
    assert(editor->placeRouteButton->text() == routeTitle ||
           (!chinese && host.width() < 900 && editor->placeRouteButton->text() == "P&&R"));
    const auto checkMenu = [&](const char *menuName, const QString &title, const char *actionName,
                               const QString &caption) {
        auto *menu = editor->findChild<QMenu *>(menuName);
        assert(menu && menu->title() == title && host.menuBar()->actions().contains(menu->menuAction()));
        auto *results = editor->findChild<QAction *>(actionName);
        assert(results && results->text() == caption && !results->isEnabled());
        assert(menu->actions().contains(results));
    };
    checkMenu("simulationMenu", chinese ? QStringLiteral("仿真(&S)") : QStringLiteral("&Simulation"),
              "showSimulationResults", chinese ? QStringLiteral("仿真波形") : QStringLiteral("Simulation Waveform"));
    checkMenu("energyMenu", chinese ? QStringLiteral("功耗分析(&N)") : QStringLiteral("E&nergy Analysis"),
              "showEnergyResults", chinese ? QStringLiteral("功耗结果") : QStringLiteral("Energy Results"));
    auto *contact = editor->findChild<QAction *>("contactUs");
    assert(contact && contact->text() == (chinese ? QStringLiteral("联系我们…") : QStringLiteral("Contact Us…")));
    QTimer::singleShot(0, [chinese] {
        auto *dialog = QApplication::activeModalWidget();
        assert(dialog && dialog->windowTitle() == (chinese ? QStringLiteral("联系我们") : QStringLiteral("Contact Us")));
        auto *bug = dialog->findChild<QPushButton *>("reportBug");
        auto *idea = dialog->findChild<QPushButton *>("suggestFeature");
        assert(bug && bug->text() == (chinese ? QStringLiteral("反馈问题") : QStringLiteral("Report a Bug")));
        assert(idea && idea->text() == (chinese ? QStringLiteral("提出建议") : QStringLiteral("Suggest a Feature")));
        dialog->close();
    });
    contact->trigger();
    assert(editor->view->backgroundBrush().color() == Qt::white);
    assert(editor->clockComboBox->itemText(0) == (chinese ? QStringLiteral("相位 0") : QStringLiteral("Phase 0")));
    auto *encode = editor->findChild<QToolButton *>("workspaceEncodeButton");
    const auto encodeTitle = chinese ? QStringLiteral("时钟相位编码") : QStringLiteral("Encode Clock Phases");
    assert(encode && encode->defaultAction() && encode->defaultAction()->text() == encodeTitle);
    assert(encode->text() == encodeTitle);
    assert(encode->toolTip().contains(chinese ? QStringLiteral("十六进制") : QStringLiteral("hexadecimal")));
    assert(editor->dragModeButton->text() == (chinese ? QStringLiteral("平移") : QStringLiteral("Pan")));
    for (auto *button : editor->buttonGroup->buttons())
        assert(!button->toolTip().isEmpty() && button->toolTip() != button->text());
    for (auto *button : {editor->selectModeButton, editor->insertModeButton, editor->dragModeButton})
        assert(!button->toolTip().isEmpty() && button->toolTip() != button->text());
    assert(editor->layerComboBox->GetSelItemText() == "Main Cell Layer");
    const auto fullLayer = chinese ? QStringLiteral("主单元层") : QStringLiteral("Main Cell Layer");
    const auto shortLayer = chinese ? QStringLiteral("主层") : QStringLiteral("Main");
    assert(editor->layerComboBox->lineEdit()->text() == fullLayer);
    if (!firstRun) {
        assert(UiScale::theme() == (chinese ? "light" : "dark"));
        assert(UiScale::percent() == (chinese ? 120 : 100));
        assert(editor->toolBox->isHidden() == chinese);
        assert(editor->verilogSourceDock->isVisible() == chinese);
        assert(editor->customStatusBar->isHidden() == chinese);
    }
    auto *action = editor->findChild<QAction *>("preferences");
    assert(action && action->text() == (chinese ? QStringLiteral("偏好设置…") : QStringLiteral("Preferences…")));
    auto *edit = host.menuBar()->actions().at(1)->menu();
    assert(edit && edit->title() == (chinese ? QStringLiteral("编辑(&E)") : QStringLiteral("&Edit")));
    assert(edit->actions().contains(action) && !host.menuBar()->actions().first()->menu()->actions().contains(action));
    auto *quality = editor->findChild<QAction *>("highQualityView");
    assert(quality && quality->text() == (chinese ? QStringLiteral("高质量渲染") : QStringLiteral("High-Quality Rendering")));
    auto *workspace = editor->findChild<QToolBar *>("workspaceToolBar");
    assert(workspace && !workspace->actions().contains(quality));
    checkInlineUtilities(workspace);
    for (bool on : {true, false}) {
        quality->trigger();
        assert(editor->scene->isHighQualityMode() == on && editor->view->isHighQualityMode() == on);
    }
    host.resize(480, 320);
    QApplication::processEvents();
    checkMenuAccess(host, editor);
    checkInlineUtilities(workspace);
    assert(editor->layerComboBox->lineEdit()->text() == shortLayer);
    // An automatically folded panel must stay enabled in Preferences.
    host.resize(760, 520);
    QApplication::processEvents();
    assert(editor->circuitSchematicDock->isHidden());
    QTimer::singleShot(0, [=] {
        auto *dialog = QApplication::activeModalWidget();
        assert(dialog && dialog->windowTitle() == (chinese ? QStringLiteral("偏好设置") : QStringLiteral("Preferences")));
        auto *language = dialog->findChild<QComboBox *>("interfaceLanguage");
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        auto *theme = dialog->findChild<QComboBox *>("colorTheme");
        auto *zoom = dialog->findChild<QSlider *>("interfaceScale");
        auto *library = dialog->findChild<QCheckBox *>("show_library");
        auto *updates = dialog->findChild<QCheckBox *>("automaticUpdates");
        assert(updates && updates->isChecked());
        auto *source = dialog->findChild<QCheckBox *>("show_source");
        auto *status = dialog->findChild<QCheckBox *>("show_status");
        assert(language && buttons && language->currentData() == expected);
        assert(library->isChecked() == !chinese && source->isChecked() == chinese);
        assert(status->isChecked() == !chinese);
        assert(dialog->findChild<QCheckBox *>("show_circuit")->isChecked());
        if (firstRun) {
            // Saving an unchanged, screen-dependent default must persist it.
            buttons->button(QDialogButtonBox::Apply)->click();
            assert(UiScale::settings().value("appearance/zoom").toInt() == zoom->value() * 10);
        }
        language->setCurrentIndex(language->findData(next));
        theme->setCurrentIndex(theme->findData(firstRun ? "light" : "dark"));
        zoom->setValue(firstRun ? 12 : 10);
        dialog->findChild<QSpinBox *>("libraryFontSize")->setValue(firstRun ? 15 : 11);
        library->setChecked(!firstRun);
        source->setChecked(firstRun);
        status->setChecked(!firstRun);
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    action->trigger();
    assert(UiScale::language() == next);
    QApplication::processEvents();
    const bool nowChinese = next == "zh_CN";
    assert(host.menuBar()->actions().first()->text() == (nowChinese ? QStringLiteral("文件(&F)") : "&File"));
    assert(action->text() == (nowChinese ? QStringLiteral("偏好设置…") : QStringLiteral("Preferences…")));
    assert(editor->clockComboBox->itemText(0) == (nowChinese ? QStringLiteral("相位 0") : "Phase 0"));
    assert(editor->placeRouteButton->menu()->title() ==
           (nowChinese ? QStringLiteral("布局布线") : "Place && Route"));
    assert(editor->layerComboBox->GetSelItemText() == "Main Cell Layer");
    return 0;
}

void checkTabPosition(TabbedMainWindow &host, MainWindow *editor)
{
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    auto *tools = editor->findChild<QToolBar *>("workspaceToolBar");
    auto *view = editor->view;
    assert(tabs && tools && tabs->isVisible() && tools->isVisible());
    assert(editor->window() == &host && view->window() == &host);
    const auto bounds = [&host](QWidget *widget) {
        return QRect(widget->mapTo(&host, QPoint()), widget->size());
    };
    assert(bounds(tools).bottom() < bounds(tabs).top());
    assert(bounds(tabs).topLeft() == bounds(view).topLeft());
    auto *preview = view->findChild<QWidget *>("previewSelector");
    assert(preview && tabs->width() + (preview->isVisible() ? preview->width() : 0) == view->width());
    if (preview->isVisible()) {
        assert(bounds(tabs).right() + 1 == bounds(preview).left());
        assert(bounds(tabs).top() == bounds(preview).top());
        assert(bounds(preview).bottom() < bounds(view->viewport()).top());
        assert(view->findChild<QToolButton *>("previewCompact")->isVisible()
               != view->findChild<QToolButton *>("previewAuto")->isVisible());
    }
    assert(bounds(tabs).bottom() < bounds(view->viewport()).top());
    for (QWidget *panel : QList<QWidget *>{editor->toolBox, editor->verilogSourceDock,
                                         editor->layoutInfoDock, editor->circuitSchematicDock}) {
        if (!panel->isVisible() || panel->window() != &host) continue;
        assert(!bounds(tabs).intersects(bounds(panel)));
    }
}

void checkMaximizeLayout(TabbedMainWindow &host, MainWindow *editor)
{
    const QSize initialSize = host.size();
    const int initialZoom = UiScale::percent();
    UiScale::setPercent(140);
    auto *tools = editor->findChild<QToolBar *>("workspaceToolBar");
    auto *activity = editor->findChild<QToolBar *>("activityBar");
    const auto bounds = [&host](QWidget *widget) {
        return QRect(widget->mapTo(&host, QPoint()), widget->size());
    };
    const auto resize = [&](QSize size) {
        host.resize(size);
        // A dock layout request can run after the initial resize event.
        for (int pass = 0; pass < 3; ++pass) {
            QApplication::processEvents();
            assert(host.size() == size);
            checkTabPosition(host, editor);
            checkInlineUtilities(tools);
            QRegion occupied;
            for (auto *widget : QList<QWidget *>{host.menuBar(), tools, activity, editor->toolBox,
                                                 editor->view, editor->circuitSchematicDock,
                                                 editor->layoutInfoDock, editor->customStatusBar}) {
                assert(!widget->visibleRegion().isEmpty());
                const auto area = bounds(widget);
                assert(host.rect().contains(area) && !occupied.intersects(area));
                occupied += area;
            }
            for (auto *action : activity->actions()) {
                auto *button = qobject_cast<QToolButton *>(activity->widgetForAction(action));
                if (button) assert(button->isVisible() && bounds(activity).contains(bounds(button)));
            }
            for (auto *button : editor->customStatusBar->findChildren<QToolButton *>())
                if (button->isVisible()) assert(bounds(editor->customStatusBar).contains(bounds(button)));
        }
    };
    // A normal window and the maximized work area on a 1080p display
    // should use the same controls at 140%, including after a larger screen.
    const QSize normal(1728, 950), maximized(1920, 1020);
    resize(normal);
    const auto icon = tools->iconSize();
    const int rail = activity->width();
    const int top = tools->height();
    resize(QSize(2548, 1495));
    assert(tools->iconSize().width() > icon.width());
    for (auto size : {normal, maximized, normal, maximized}) {
        resize(size);
        assert(tools->iconSize() == icon && tools->height() == top && activity->width() == rail);
    }
    UiScale::setPercent(initialZoom);
    host.resize(initialSize);
    QApplication::processEvents();
}

void checkWorkspaceResize(TabbedMainWindow &host, MainWindow *editor)
{
    assert(UiScale::percent() == 100);
    const auto resize = [&host, editor](int width, int height) {
        host.resize(width, height);
        QApplication::processEvents();
        assert(host.size() == QSize(width, height));
        checkMenuAccess(host, editor);
        checkTabPosition(host, editor);
        auto *bar = editor->findChild<QToolBar *>("workspaceToolBar");
        assert(bar && editor->clockComboBox->isVisible());
        checkInlineUtilities(bar);
        for (auto *other : editor->findChildren<QToolBar *>(QString(), Qt::FindDirectChildrenOnly)) {
            if (other->isVisible() && editor->toolBarArea(other) == Qt::TopToolBarArea)
                assert(other == bar);
        }
        // Keep the commands in one row without an expanding gap between groups.
        int end = 0;
        for (auto *action : bar->actions()) {
            auto *widget = bar->widgetForAction(action);
            if (!widget || !widget->isVisible() || widget->size().isEmpty() || action->isSeparator()) continue;
            if (!qobject_cast<QAbstractButton *>(widget) && !qobject_cast<QComboBox *>(widget)) continue;
            const QRect bounds(widget->mapTo(bar, QPoint()), widget->size());
            assert(bar->rect().contains(bounds) && bounds.left() >= end);
            assert(bounds.left() - end <= bar->iconSize().width() + 12);
            assert(bounds.top() <= bar->rect().center().y() && bounds.bottom() >= bar->rect().center().y());
            end = bounds.right() + 1;
        }
        for (const auto *name : {"showSimulationResults", "showEnergyResults"}) {
            auto *action = editor->findChild<QAction *>(name);
            assert(action && !bar->actions().contains(action));
        }
        const QList<QWidget *> workflow{
            bar->widgetForAction(editor->findChild<QAction *>("addCellLayer")),
            bar->widgetForAction(editor->findChild<QAction *>("deleteCellLayer")),
            editor->layerComboBox,
            editor->selectModeButton, editor->insertModeButton, editor->dragModeButton,
            bar->widgetForAction(editor->findChild<QAction *>("cellGrid")),
            bar->widgetForAction(editor->findChild<QAction *>("clockZones")),
            editor->clockComboBox, editor->placeRouteButton};
        int right = 0;
        for (auto *widget : workflow) {
            assert(widget && widget->isVisible() && bar->isAncestorOf(widget));
            const int x = widget->mapTo(&host, QPoint()).x();
            assert(x >= right);
            right = x + widget->width();
        }
        assert(right <= width);
    };
    // Window size changes can compact the controls without changing the user's zoom.
    auto *tabs = qobject_cast<QStackedWidget *>(host.centralWidget());
    assert(tabs);
    const QList<QWidget *> tools{editor->placeRouteButton, editor->selectModeButton,
                                 editor->clockComboBox, editor->layerComboBox->lineEdit(),
                                 editor->clockComboBox->view(), editor->layerComboBox->view(),
                                 editor->toolBox->tabBar(), editor->buttonGroup->buttons().first()};
    const QList<QWidget *> controls{host.menuBar(), host.findChild<QTabBar *>("editorTabs"),
                                    editor->layoutInfoTable, editor->phaseCodecTable};
    const auto checkFonts = [&](int zoom, int textPixels, int toolPixels = 11) {
        assert(UiScale::percent() == zoom);
        assert(UiScale::settings().value("appearance/zoom").toInt() == zoom);
        auto *status = editor->customStatusBar->findChild<QToolButton *>("windowZoom");
        assert(status && status->font().pixelSize() == textPixels + 1);
        for (auto *control : controls + tools) {
            assert(control);
            const int expectedPixels = tools.contains(control) ? toolPixels : textPixels;
            const auto size = control->font().pixelSize();
            if (size != expectedPixels)
                qFatal("Expected %d px, got %d for %s %s at zoom %d", expectedPixels, size,
                       control->metaObject()->className(), qPrintable(control->objectName()), zoom);
        }
    };
    resize(1280, 750);
    checkFonts(100, 11);
    auto *workspace = editor->findChild<QToolBar *>("workspaceToolBar");
    auto *activity = editor->findChild<QToolBar *>("activityBar");
    assert(workspace && workspace->iconSize().width() == 20);
    assert(activity && activity->width() <= 36 && activity->iconSize().width() == 19);
    // A source buffer initially needs just the editor and algorithm list.
    assert(!editor->toolBox->isVisible() && editor->verilogSourceDock->isVisible());
    assert(!editor->layoutInfoDock->isVisible() && !editor->circuitSchematicDock->isVisible());
    for (const auto *panel : {"panel_library", "panel_circuit", "panel_layout"})
        editor->findChild<QAction *>(panel)->trigger();
    QApplication::processEvents();
    assert(editor->toolBox->isVisible() && editor->verilogSourceDock->isVisible());
    assert(editor->circuitSchematicDock->isVisible() && editor->layoutInfoDock->isVisible());

    // The separator must move the canvas during the drag, before mouse release.
    auto *splitter = editor->splitter;
    auto *handle = splitter->handle(splitter->indexOf(editor->view));
    assert(handle && handle->isVisible() && handle->width() >= 4);
    const auto drag = [handle](QEvent::Type type, QPoint global) {
        QMouseEvent event(type, handle->mapFromGlobal(global), global,
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(handle, &event);
    };
    const QPoint start = handle->mapToGlobal(handle->rect().center());
    const QPoint end = start + QPoint(40, 0);
    const int sourceWidth = editor->verilogSourceDock->width();
    const int canvasWidth = editor->view->width();
    drag(QEvent::MouseButtonPress, start);
    drag(QEvent::MouseMove, end);
    assert(editor->verilogSourceDock->width() > sourceWidth && editor->view->width() < canvasWidth);
    checkTabPosition(host, editor);
    drag(QEvent::MouseButtonRelease, end);
    assert(UiScale::settings().value("workspace/source").toDouble() > 0.4);

    auto *circuit = editor->findChild<QAction *>("panel_circuit");
    assert(circuit && circuit->isChecked());
    circuit->trigger();
    resize(800, 560);
    checkFonts(100, 11);
    assert(editor->circuitSchematicDock->isHidden() && editor->layoutInfoDock->isHidden());
    assert(editor->toolBox->isVisible() && editor->verilogSourceDock->isVisible());

    // Applying only zoom in Preferences must not reopen folded panels.
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        assert(dialog && dialog->objectName() == "preferencesDialog");
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        auto *zoom = dialog->findChild<QSlider *>("interfaceScale");
        auto *layout = dialog->findChild<QCheckBox *>("show_layout");
        auto *circuit = dialog->findChild<QCheckBox *>("show_circuit");
        assert(buttons && zoom && layout && circuit);
        assert(layout->isChecked() && !circuit->isChecked());
        zoom->setValue(15);
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    editor->findChild<QAction *>("preferences")->trigger();
    QApplication::processEvents();
    assert(UiScale::percent() == 150);
    assert(editor->toolBox->isHidden() && editor->verilogSourceDock->isVisible());
    assert(editor->view->width() > host.width() / 3);
    resize(1024, 600);
    checkFonts(150, 14);
    assert(workspace->iconSize().width() <= 21 && activity->iconSize().width() <= 20);
    resize(800, 600);
    checkFonts(150, 12);
    resize(640, 480);
    checkFonts(150, 11);
    assert(editor->layerComboBox->lineEdit()->text() == "Main");
    assert(editor->layerComboBox->GetSelItemText() == "Main Cell Layer");
    assert(editor->clockComboBox->isVisible() && editor->layerComboBox->isVisible());
    assert(activity && activity->widgetForAction(editor->findChild<QAction *>("preferences"))->isVisible());
    assert(editor->clockComboBox->mapTo(&host, editor->clockComboBox->rect().topRight()).x() < host.width());
    assert(editor->selectModeButton->toolButtonStyle() == Qt::ToolButtonIconOnly);

    resize(480, 320);
    checkFonts(150, 11);
    assert(editor->placeRouteButton->isVisible() && editor->clockComboBox->isVisible());
    // Logical workspace sizes, including portrait, high DPI and ultrawide.
    for (const auto size : {QSize(720, 1280), QSize(960, 492), QSize(1093, 566),
                            QSize(1280, 672), QSize(1366, 720), QSize(1440, 852),
                            QSize(1536, 816), QSize(1600, 852), QSize(1920, 1032),
                            QSize(2560, 1392), QSize(3440, 1392), QSize(3840, 2112)}) {
        resize(size.width(), size.height());
        assert(UiScale::percent() == 150);
    }
    resize(2548, 1495);
    checkFonts(150, 18, 18);
    assert(workspace && workspace->iconSize().width() >= 38);
    assert(activity->iconSize().width() == UiScale::px(24, 150));
    assert(activity->iconSize().width() < workspace->iconSize().width());
    assert(editor->selectModeButton->toolButtonStyle() == Qt::ToolButtonTextBesideIcon);
    assert(editor->toolBox->width() < 185);
    for (auto *cell : editor->buttonGroup->buttons()) {
        assert(cell->iconSize().width() >= 22 && cell->iconSize().width() <= 25);
        assert(cell->iconSize().width() < workspace->iconSize().width());
        assert(cell->icon().actualSize(cell->iconSize()) == cell->iconSize());
    }
    auto *logo = host.menuBar()->cornerWidget(Qt::TopLeftCorner);
    assert(logo && logo->isVisible() && logo->height() >= 32);

    UiScale::setPercent(100);
    resize(1280, 750);
    checkFonts(100, 11);
    assert(editor->toolBox->isVisible() && editor->verilogSourceDock->isVisible());
    assert(editor->view->width() > editor->verilogSourceDock->width());
    assert(editor->layoutInfoDock->isVisible() && editor->circuitSchematicDock->isHidden());
    circuit->trigger();
    assert(editor->circuitSchematicDock->isVisible());

    // Height alone can fold the right column. Manually closed panes stay closed.
    resize(1280, 425);
    assert(editor->circuitSchematicDock->isHidden() && editor->layoutInfoDock->isHidden());
    resize(1280, 750);
    assert(editor->circuitSchematicDock->isVisible() && editor->layoutInfoDock->isVisible());
    assert(editor->verilogSourceEditor->lineWrapMode() == QPlainTextEdit::WidgetWidth);

    // Switching palettes must not take more canvas space.
    const int libraryWidth = editor->toolBox->width();
    const int paletteCanvasWidth = editor->view->width();
    assert(libraryWidth < 160);
    editor->toolBox->setCurrentIndex(1);
    QApplication::processEvents();
    assert(editor->toolBox->width() == libraryWidth && editor->view->width() == paletteCanvasWidth);
    for (int page = 0; page < editor->toolBox->count(); ++page) {
        editor->toolBox->setCurrentIndex(page);
        const auto *group = page == 0 ? editor->buttonGroup : page == 1 ? editor->tileGroup : editor->clockSchemeGroup;
        assert(group->buttons().size() == (page == 0 ? 7 : page == 1 ? 10 : 6));
        for (int width : {100, 260}) {
            splitter->setSizes({width, 285, 410});
            QApplication::processEvents();
            QSet<int> columns, rows;
            for (auto *item : group->buttons()) {
                assert(item->isVisible() && item->width() >= item->fontMetrics().horizontalAdvance(item->text()));
                assert(editor->toolBox->rect().contains(item->mapTo(editor->toolBox, item->rect().bottomRight())));
                const auto center = item->mapTo(editor->toolBox, item->rect().center());
                if (page == 0 && group->id(item) == int(CellType::NormalCell)) {
                    assert(item->width() > editor->toolBox->width() / 2);
                    assert(qAbs(center.x() - editor->toolBox->width() / 2) <= 1);
                } else {
                    columns.insert(center.x());
                }
                rows.insert(center.y());
            }
            assert(columns.size() == 2 && rows.size() == (page == 0 ? 4 : page == 1 ? 5 : 3));
        }
    }
    editor->toolBox->setCurrentIndex(0);
    splitter->setSizes({146, 335, 565});
    QApplication::processEvents();
}

void checkSchematicResize()
{
    CircuitSchematicView view;
    view.setCircuit("demo", {{0, "a", "IN", {0, 0}}, {1, "y", "OUT", {2, 2}}},
                    {{0, 1, {QPoint(0, 0), QPoint(2, 0), QPoint(2, 2)}}});
    view.show();
    for (const auto size : {QSize(307, 233), QSize(306, 232), QSize(420, 225)}) {
        view.resize(size);
        QApplication::processEvents();
        assert(!view.horizontalScrollBar()->isVisible() && !view.verticalScrollBar()->isVisible());
        assert(QRectF(view.viewport()->rect()).contains(view.viewportTransform().mapRect(view.sceneRect())));
    }
    view.zoomIn();
    const auto zoom = view.transform();
    view.resize(270, 180);
    QApplication::processEvents();
    assert(view.transform() == zoom);
    view.fitToCircuit();
    QApplication::processEvents();
    assert(!view.horizontalScrollBar()->isVisible() && !view.verticalScrollBar()->isVisible());

    view.setCircuit("wide", {{0, "a", "IN", {0, 0}}, {1, "y", "OUT", {40, 0}}},
                    {{0, 1, {QPoint(0, 0), QPoint(40, 0)}}});
    QApplication::processEvents();
    const auto fit = view.transform().m11();
    assert(fit < 0.15);
    view.zoomOut();
    assert(view.transform().m11() < fit);
    view.zoomIn();
    assert(qFuzzyCompare(view.transform().m11(), fit));
    QWheelEvent wheel({}, {}, {}, QPoint(0, 2), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view.viewport(), &wheel);
    assert(view.transform().m11() > fit && view.transform().m11() < fit * 1.01);
    view.zoomOut();
    assert(qFuzzyCompare(view.transform().m11(), fit));
}

void checkWelcomePage()
{
    QTemporaryDir files;
    assert(files.isValid());
    const QString source = files.filePath("input.sv"), layout = files.filePath("a&b.ifcn");
    for (const auto &path : {source, layout}) {
        QFile file(path);
        assert(file.open(QIODevice::WriteOnly));
        file.close();
        QCADView::rememberDesign(path);
    }
    QCADView::rememberDesign(source);
    QCADView::rememberDesign(files.filePath("missing.v"));

    QCADView view;
    view.resize(840, 520);
    view.show();
    QApplication::processEvents();
    auto *home = view.findChild<QWidget *>("welcome");
    auto *methods = view.findChild<QTabBar *>("startCircuitFamily");
    assert(home && home->isVisible() && methods && methods->isVisible());
    const auto familyPosition = methods->mapTo(&view, {});
    methods->setCurrentIndex(1);
    QApplication::processEvents();
    assert(methods->mapTo(&view, {}) == familyPosition);
    methods->setCurrentIndex(0);
    bool manual = false, opened = false, imported = false;
    QObject::connect(&view, &QCADView::manualRequested, [&] { manual = true; });
    QObject::connect(&view, &QCADView::openRequested, [&] { opened = true; });
    QObject::connect(&view, &QCADView::importRequested, [&] { imported = true; });
    for (const auto *name : {"newDesign", "openDesign", "importVerilog"}) {
        auto *button = home->findChild<QPushButton *>(name);
        assert(button && !button->visibleRegion().isEmpty());
        button->click();
    }
    assert(manual && opened && imported);

    QStringList recent;
    QObject::connect(&view, &QCADView::recentRequested, [&](const QString &path) { recent << path; });
    const auto entries = home->findChildren<QPushButton *>("recentDesign");
    assert(entries.size() >= 2);
    for (auto *button : entries)
        if (button->isVisible()) button->click();
    assert(recent.mid(0, 2) == QStringList({source, layout}));
    assert(recent.count(source) == 1 && recent.count(layout) == 1);
    assert(entries.first()->findChild<QLabel *>("recentFile")->text() == "input.sv");

    view.setSourceReady(true);
    view.resize(350, 490);
    QApplication::processEvents();
    assert(!home->isVisible() && !methods->visibleRegion().isEmpty());
    assert(QFile::remove(source));
    view.setSourceReady(false);
    view.resize(780, 475);
    QApplication::processEvents();
    assert(home->isVisible() && entries.first()->accessibleName() == "a&b.ifcn");
    assert(entries.first()->findChild<QLabel *>("recentFile")->text() == "a&b.ifcn");
    view.setEmptyStateVisible(false);
    assert(!home->isVisible() && !methods->isVisible());
}

void checkDesignWorkspaces()
{
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    host.resize(1440, 850);
    host.show();
    QApplication::processEvents();
    auto *tabs = qobject_cast<QStackedWidget *>(host.centralWidget());
    auto *editor = qobject_cast<MainWindow *>(tabs->currentWidget());
    auto *bar = editor->customStatusBar;
    auto *canvas = bar->findChild<QToolButton *>("canvasZoom");
    auto *fit = bar->findChild<QToolButton *>("fitCanvas");
    assert(editor->toolBox->isVisible() && editor->verilogSourceDock->isHidden());
    assert(editor->circuitSchematicDock->isVisible() && editor->layoutInfoDock->isVisible());
    assert(!editor->phaseCodecDock->isHidden() && !editor->structure3DDock->isHidden());
    assert(editor->circuitSchematicDock->findChild<QLabel *>("schematicHint")->isVisible());
    const auto details = editor->tabifiedDockWidgets(editor->layoutInfoDock);
    assert(details.contains(editor->phaseCodecDock) && details.contains(editor->structure3DDock));
    checkTabPosition(host, editor);
    auto *activity = editor->findChild<QToolBar *>("activityBar");
    auto *sourceAction = editor->findChild<QAction *>("panel_source");
    auto *sourceButton = qobject_cast<QToolButton *>(activity->widgetForAction(sourceAction));
    assert(sourceButton && sourceButton->isVisible() && !sourceAction->isChecked());
    const auto panelIcon = sourceButton->icon();
    const auto normal = panelIcon.pixmap(activity->iconSize(), QIcon::Normal, QIcon::Off).toImage();
    const auto open = panelIcon.pixmap(activity->iconSize(), QIcon::Normal, QIcon::On).toImage();
    assert(!open.isNull() && !normal.isNull() && normal != open);
    sourceButton->click();
    QApplication::processEvents();
    assert(editor->verilogSourceDock->isVisible() && sourceAction->isChecked());
    checkTabPosition(host, editor);
    sourceButton->click();
    QApplication::processEvents();
    assert(editor->verilogSourceDock->isHidden() && !sourceAction->isChecked());
    checkTabPosition(host, editor);
    assert(!canvas->isVisible() && !fit->isVisible());
    editor->view->findChild<QPushButton *>("newDesign")->click();
    QApplication::processEvents();
    assert(editor->insertModeButton->isChecked() && editor->toolBox->isVisible());
    assert(editor->layoutInfoDock->isVisible() && editor->circuitSchematicDock->isVisible());
    checkTabPosition(host, editor);
    editor->selectModeButton->click();
    assert(!editor->view->findChild<QWidget *>("startPanel")->isVisible());
    assert(canvas->isVisible() && fit->isVisible());
    checkMaximizeLayout(host, editor);
    const int zoom = UiScale::percent();
    const auto preset = [canvas](const QString &label) -> QAction * {
        for (auto *action : canvas->menu()->actions())
            if (action->text() == label) return action;
        return nullptr;
    };
    assert(preset("1%") && !preset("1%")->isVisible());
    assert(preset("25%") && preset("25%")->isVisible());
    preset("25%")->trigger();
    assert(editor->view->transform().m11() == 0.25 && canvas->text().contains("25%"));
    assert(UiScale::percent() == zoom);
    editor->scene->addRect(500, 600, 150, 200);
    fit->click();
    assert(editor->view->transform().m11() > 0.25 && UiScale::percent() == zoom);

    // A mapped circuit may only just fit the viewport at a few percent.
    // The menu should allow an overview below fit and an exact return to it.
    editor->scene->beginFastRenderBuild(1);
    editor->scene->addFastClock(240, 240, 0);
    editor->scene->addFastClock(32540, 28340, 1);
    editor->scene->finalizeFastRenderBuild();
    fit->click();
    QApplication::processEvents();
    const auto fitted = editor->view->transform().m11();
    assert(fitted < 0.05 && fitted > 0.01 && preset("1%")->isVisible());
    preset("1%")->trigger();
    assert(qFuzzyCompare(editor->view->transform().m11(), 0.01));
    fit->click();
    assert(qFuzzyCompare(editor->view->transform().m11(), fitted));
    host.resize(480, 320);
    QApplication::processEvents();
    assert(host.size() == QSize(480, 320));
    checkTabPosition(host, editor);
    const auto onScreen = editor->view->viewportTransform().mapRect(editor->scene->fastRenderBounds());
    assert(QRectF(editor->view->viewport()->rect()).contains(onScreen));
    assert(editor->view->transform().m11() < fitted);
    editor->scene->clearFastRender();
    host.resize(1440, 850);
    QApplication::processEvents();
    fit->click();

    auto *panel = editor->layoutInfoDock->widget()->findChild<QWidget *>("panelTitle");
    const auto twice = [panel] {
        QMouseEvent click(QEvent::MouseButtonDblClick, QPoint(8, 8), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(panel, &click);
        QApplication::processEvents();
    };
    twice();
    assert(editor->layoutInfoFloatWindow && editor->layoutInfoFloatWindow->isMaximized());
    twice();
    assert(!editor->layoutInfoFloatWindow && editor->layoutInfoDock->isVisible());
    editor->findChild<QAction *>("panel_library")->trigger();
    assert(editor->toolBox->isHidden());
    editor->findChild<QAction *>("resetWorkspace")->trigger();
    QApplication::processEvents();
    assert(editor->toolBox->isVisible() && !editor->scene->items().isEmpty());

    // Opening a folded inspector must leave all its controls reachable.
    // The cell palette's preference survives the temporary space constraint.
    const auto library = UiScale::settings().value("panels/library");
    host.resize(480, 320);
    QApplication::processEvents();
    editor->findChild<QAction *>("panel_phase")->trigger();
    QApplication::processEvents();
    // Folding the library posts a second layout request for the dock area.
    QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    assert(!editor->phaseCodecDock->visibleRegion().isEmpty());
    assert(host.rect().contains(editor->phaseCodecDock->mapTo(&host, editor->phaseCodecDock->rect().bottomRight())));
    assert(editor->toolBox->isHidden() && UiScale::settings().value("panels/library") == library);
    host.resize(1440, 850);
    QApplication::processEvents();
    assert(editor->toolBox->isVisible());

    const auto source = QStringLiteral("module top(input a, input b, output y); assign y=a&b; endmodule");
    const auto sourcePath = QStringLiteral("examples/a&b.v");
    auto *next = host.openVerilogSourceInNewTab(source, sourcePath);
    QEventLoop wait;
    QTimer::singleShot(450, &wait, &QEventLoop::quit);
    wait.exec();
    assert(next->verilogSourceDock->isHidden() && next->verilogSourceContent() == source);
    next->findChild<QAction *>("panel_source")->trigger();
    QApplication::processEvents();
    assert(next->verilogSourceDock->isVisible() && next->toolBox->isHidden());
    assert(next->circuitSchematicDock->isVisible() && next->layoutInfoDock->isHidden());
    assert(!next->logicSchematicView->scene()->items().isEmpty());
    assert(next->logicSchematicView->isVisible());
    assert(next->schematicTabs->currentIndex() == 0 && !next->schematicTabs->isTabEnabled(1));
    assert(!next->circuitSchematicDock->findChild<QLabel *>("schematicHint")->isVisible());
    assert(next->scene->items().isEmpty() && !next->isWindowModified());
    checkTabPosition(host, next);
    auto *documents = host.findChild<QTabBar *>("editorTabs");
    assert(documents->count() == 2 && documents->currentIndex() == 1);
    assert(documents->tabToolTip(1) == sourcePath && documents->tabText(1) == "a&&b.v");
    documents->moveTab(1, 0);
    assert(tabs->currentWidget() == next && documents->currentIndex() == 0);
    // Switching documents changes the left panel width. A tiny motion while
    // clicking must not accidentally reorder the tabs under the mouse.
    const auto initialBar = documents->geometry();
    const QPoint position = documents->mapToGlobal(documents->tabRect(1).center());
    const auto mouse = [&](QEvent::Type type, QPoint global) {
        QMouseEvent event(type, documents->mapFromGlobal(global), global,
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(documents, &event);
    };
    mouse(QEvent::MouseButtonPress, position);
    assert(documents->geometry() == initialBar);
    mouse(QEvent::MouseMove, position + QPoint(1, 0));
    mouse(QEvent::MouseButtonRelease, position + QPoint(1, 0));
    QApplication::processEvents();
    assert(tabs->currentWidget() == editor && documents->currentIndex() == 1);
    checkTabPosition(host, editor);
    documents->setCurrentIndex(0);
    QApplication::processEvents();
    assert(tabs->currentWidget() == next);
    host.resize(640, 480);
    QApplication::processEvents();
    assert(next->circuitSchematicDock->isHidden() && next->verilogSourceDock->isVisible());
    checkTabPosition(host, next);
    next->verilogSourceEditor->setPlainText("module partial;");
    QTimer::singleShot(450, &wait, &QEventLoop::quit);
    wait.exec();
    host.resize(1440, 850);
    QApplication::processEvents();
    assert(next->circuitSchematicDock->isHidden());
    assert(next->logicSchematicView->scene()->items().isEmpty());
    host.openNewTab();
    QApplication::processEvents();
    assert(documents->count() == 3 && tabs->currentWidget() != next);
    documents->tabCloseRequested(documents->currentIndex());
    QApplication::processEvents();
    assert(documents->count() == 2);
    checkTabPosition(host, qobject_cast<MainWindow *>(tabs->currentWidget()));
}

void checkCanvasResize()
{
    const QRectF layout(-420, -225, 960, 500);
    QGraphicsScene scene(QRectF(layout.topLeft(), QSizeF(5000, 5000)));
    QCADView view;
    view.setScene(&scene);
    view.setEmptyStateVisible(false);
    view.resize(800, 500);
    view.show();
    QApplication::processEvents();
    view.fitLayout(layout);
    for (const auto &size : {QSize(320, 420), QSize(480, 140)}) {
        view.resize(size);
        QApplication::processEvents();
        const QRectF visible(view.viewport()->rect());
        const auto bounds = view.viewportTransform().mapRect(layout);
        assert(visible.contains(bounds));
        assert((bounds.center() - visible.center()).manhattanLength() < 3);
    }
    view.scale(1.5, 1.5);
    const auto manualZoom = view.transform();
    view.resize(700, 480);
    QApplication::processEvents();
    assert(view.transform() == manualZoom);
}

void shortcut(QWidget *target, int key, int expected)
{
    target->window()->activateWindow();
    target->setFocus();
    QApplication::processEvents();
    QKeyEvent press(QEvent::KeyPress, key, Qt::ControlModifier);
    QKeyEvent release(QEvent::KeyRelease, key, Qt::ControlModifier);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &release);
    QApplication::processEvents();
    assert(UiScale::percent() == expected);
}

void editPreferences(MainWindow *editor)
{
    auto *action = editor->findChild<QAction *>("preferences");
    assert(action && action->isEnabled());
    QTimer::singleShot(0, [editor] {
        auto *dialog = QApplication::activeModalWidget();
        assert(dialog && dialog->objectName() == "preferencesDialog");
        auto *theme = dialog->findChild<QComboBox *>("colorTheme");
        auto *language = dialog->findChild<QComboBox *>("interfaceLanguage");
        auto *zoom = dialog->findChild<QSlider *>("interfaceScale");
        auto *fontSize = dialog->findChild<QSpinBox *>("libraryFontSize");
        auto *source = dialog->findChild<QCheckBox *>("show_source");
        auto *library = dialog->findChild<QCheckBox *>("show_library");
        auto *tray = dialog->findChild<QCheckBox *>("closeToTray");
        assert(tray && tray->isChecked() && tray->text().contains("system tray"));
        assert(tray->toolTip().contains("Without a system tray"));
        auto *updates = dialog->findChild<QCheckBox *>("automaticUpdates");
        assert(updates && updates->isChecked());
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        assert(theme && language && zoom && source && library && buttons);
        assert(theme->currentText() == "One Monokai");
        assert(theme->currentData() == "dark" && language->currentData() == "en");
        assert(zoom->minimum() == 7 && zoom->maximum() == 15);
        assert(source->isChecked() && library->isChecked());

        // A font-only Apply must update the open Tiles palette without scaling the rest of the editor.
        auto *fan = editor->findChild<QAbstractButton *>("tileFan3");
        const auto cellSize = editor->buttonGroup->buttons().first()->font().pixelSize();
        const auto canvasSize = editor->view->font().pixelSize();
        assert(fontSize && fontSize->minimum() == 10 && fontSize->maximum() == 16 && fontSize->value() == 10);
        assert(UiScale::percent() == 100 && fan && fan->font().pixelSize() == 10);
        editor->toolBox->setCurrentIndex(1);
        fontSize->setValue(16);
        buttons->button(QDialogButtonBox::Apply)->click();
        QApplication::processEvents();
        assert(fan->isVisible() && fan->font().pixelSize() == 16);
        assert(fan->width() >= fan->fontMetrics().horizontalAdvance(fan->text()));
        assert(editor->buttonGroup->buttons().first()->font().pixelSize() == cellSize);
        assert(editor->view->font().pixelSize() == canvasSize && UiScale::percent() == 100);
        editor->toolBox->setCurrentIndex(0);

        theme->setCurrentIndex(theme->findData("light"));
        language->setCurrentIndex(language->findData("zh_CN"));
        zoom->setValue(7);
        source->setChecked(false);
        library->setChecked(false);
        tray->setChecked(false);
        updates->setChecked(false);
        buttons->button(QDialogButtonBox::Apply)->click();
        assert(dialog->isVisible());
        QApplication::processEvents();
        assert(dialog->windowTitle() == QStringLiteral("偏好设置"));
        assert(buttons->button(QDialogButtonBox::Apply)->text() == QStringLiteral("应用"));
        assert(theme->currentText() == QStringLiteral("浅色"));
        assert(tray->text().contains(QStringLiteral("系统托盘")));
        assert(tray->toolTip().contains(QStringLiteral("系统托盘不可用")));
        assert(!UiScale::settings().value("general/closeToTray", true).toBool());
        assert(updates->text() == QStringLiteral("启动时在 GitHub 检查更新"));
        assert(!UiScale::settings().value("updates/automatic", true).toBool());
        assert(!UiScale::isDark() && UiScale::percent() == 70 && UiScale::language() == "zh_CN");
        assert(editor->view->backgroundBrush().color() == Qt::white);
        assert(editor->verilogSourceDock->isHidden() && editor->toolBox->isHidden());

        // Cancel discards only edits made since Apply.
        theme->setCurrentIndex(theme->findData("dark"));
        language->setCurrentIndex(language->findData("en"));
        zoom->setValue(15);
        fontSize->setValue(12);
        source->setChecked(true);
        library->setChecked(true);
        tray->setChecked(true);
        updates->setChecked(true);
        buttons->button(QDialogButtonBox::Cancel)->click();
    });
    action->trigger();
    QApplication::processEvents();
    assert(UiScale::theme() == "light" && UiScale::percent() == 70 && UiScale::language() == "zh_CN");
    assert(UiScale::libraryFontSize() == 16 && UiScale::settings().value("appearance/libraryFontSize").toInt() == 16);
    assert(action->text() == QStringLiteral("偏好设置…"));
    assert(editor->verilogSourceDock->isHidden() && editor->toolBox->isHidden());
}

void saveSource(MainWindow *editor, const QString &path)
{
    assert(editor->verilogSourceEditor->document()->isModified());
    const auto expected = editor->verilogSourceContent().toUtf8();
    QTimer::singleShot(0, [path] {
        auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        assert(prompt && prompt->button(QMessageBox::Save));
        prompt->button(QMessageBox::Save)->click();
        QTimer::singleShot(0, [path] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            assert(dialog);
            dialog->selectFile(path);
            QMetaObject::invokeMethod(dialog, "accept");
        });
    });
    assert(editor->maybeSave());
    QFile saved(path);
    assert(saved.open(QIODevice::ReadOnly) && saved.readAll() == expected);
    assert(!editor->verilogSourceEditor->document()->isModified());
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    const bool child = argc == 5 && QByteArray(argv[1]) == "--language-session";
    const auto config = child ? QString::fromLocal8Bit(argv[2]) : dir.path();
    qputenv("XDG_CONFIG_HOME", config.toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    if (!child) {
        const auto checkLanguage = [&](QString current, QString next) {
            const auto code = QProcess::execute(app.applicationFilePath(),
                {"--language-session", dir.filePath("language"), current, next});
            if (code != 0) qFatal("Language session failed (%d)", code);
        };
        checkLanguage("en", "zh_CN");
        checkLanguage("zh_CN", "en");
        checkLanguage("en", "en");
    }
    // Recreate a 0.12.2 profile with an implicitly saved default. The third
    // session must still honor a deliberate choice of 11 px in the new UI.
    if (child && QByteArray(argv[3]) == "en" && QByteArray(argv[4]) == "zh_CN")
        UiScale::settings().setValue("appearance/libraryFontSize", 11);
    UiScale::initialize();
    assert(UiScale::defaultPercent({2560, 1600}) == 100);
    assert(UiScale::defaultPercent({1920, 1080}) == 100);
    assert(UiScale::defaultPercent({1280, 800}) == 100);
    assert(UiScale::defaultPercent({1024, 600}) == 90);
    assert(UiScale::style("font-size: @uiFont;", 100) == "font-size: 13px;");
    assert(UiScale::style("font-size: @uiFont;", 70) == "font-size: 12px;");
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    auto *tabs = qobject_cast<QStackedWidget *>(host.centralWidget());
    assert(tabs);
    auto *first = qobject_cast<MainWindow *>(tabs->currentWidget());
    assert(first);
    first->disableStartupRestore();
    host.show();
    QApplication::processEvents();
    checkFonts(host, first);
    if (child)
        return languageSession(host, first, QString::fromLocal8Bit(argv[3]), QString::fromLocal8Bit(argv[4]));
    assert(UiScale::isDark() && first->view->backgroundBrush().color() == Qt::white);

    const QString source = "module counter;\n  /* sample\n     comment */ wire x = 1'b1;\nendmodule\n";
    first->setVerilogSourceContent(source);
    assert(first->verilogSourceDock->isHidden());
    first->findChild<QAction *>("panel_source")->trigger();
    QApplication::processEvents();
    auto *code = first->verilogSourceEditor;
    code->moveCursor(QTextCursor::End);
    code->insertPlainText("// edited\n");
    QApplication::processEvents();
    assert(code->findChild<QWidget *>("verilogLineNumbers"));
    assert(!code->document()->firstBlock().layout()->formats().isEmpty());
    assert(!code->extraSelections().isEmpty());
    first->view->scale(1.5, 1.5);
    const auto canvas = first->view->transform();
    shortcut(code, Qt::Key_0, 100);
    const auto originalSize = code->font().pointSizeF();
    shortcut(code, Qt::Key_Equal, 110);
    assert(code->font().pointSizeF() > originalSize);
    shortcut(code, Qt::Key_Minus, 100);
    assert(code->font().pointSizeF() == originalSize);
    QWheelEvent wheel({}, {}, {}, QPoint(0, 120), Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(code->viewport(), &wheel);
    assert(qAbs(code->font().pointSizeF() - originalSize - 1) < 0.01 && UiScale::percent() == 100);
    checkWorkspaceResize(host, first);
    editPreferences(first);
    host.resize(800, 560);
    QApplication::processEvents();
    assert(host.width() <= 800 && host.height() <= 560);
    assert(first->view->transform() == canvas);
    // The initial size varies with the logical screen width. The editor's
    // one-point wheel adjustment survives the change to 70% window zoom.
    checkFonts(host, first);
    assert(qAbs(code->font().pointSizeF() - UiScale::codeFont(11, 70).pointSizeF() - 1) < 0.01);
    assert(first->verilogSourceContent() == source + "// edited\n");
    assert(code->document()->isModified() && code->document()->isUndoAvailable());

    host.openNewTab();
    auto *second = qobject_cast<MainWindow *>(tabs->currentWidget());
    assert(second && second != first);
    second->disableStartupRestore();
    QApplication::processEvents();
    assert(second->verilogSourceDock->isHidden() && second->toolBox->isHidden());
    checkFonts(host, second);
    assert(second->verilogSourceEditor->font().pointSizeF() == UiScale::codeFont(11).pointSizeF());
    second->window()->activateWindow();
    second->view->setFocus();
    QApplication::processEvents();
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        assert(dialog && dialog->objectName() == "preferencesDialog");
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        auto *zoom = dialog->findChild<QSlider *>("interfaceScale");
        assert(buttons && zoom && zoom->value() == 7);
        auto *fontSize = dialog->findChild<QSpinBox *>("libraryFontSize");
        assert(fontSize && fontSize->value() == 16);
        auto *updates = dialog->findChild<QCheckBox *>("automaticUpdates");
        assert(updates && !updates->isChecked());
        auto *tray = dialog->findChild<QCheckBox *>("closeToTray");
        assert(tray && !tray->isChecked());
        buttons->button(QDialogButtonBox::RestoreDefaults)->click();
        assert(fontSize->value() == 10 && UiScale::libraryFontSize() == 16);
        assert(tray->isChecked() && !UiScale::settings().value("general/closeToTray", true).toBool());
        assert(updates->isChecked());
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    auto *preferences = second->findChild<QAction *>("preferences");
    assert(preferences);
    // The active tab owns the preference shortcut even with several pages open.
    QKeyEvent open(QEvent::KeyPress, Qt::Key_Comma, Qt::ControlModifier);
    QApplication::sendEvent(second->view, &open);
    QApplication::processEvents();
    assert(UiScale::isDark() && UiScale::language() == "en" && UiScale::percent() == 100);
    assert(UiScale::libraryFontSize() == 10 && second->tileGroup->buttons().first()->font().pixelSize() == 10);
    assert(preferences->text() == QStringLiteral("Preferences…"));
    assert(first->findChild<QAction *>("preferences")->text() == preferences->text());
    assert(second->view->backgroundBrush().color() == Qt::white);
    assert(second->verilogSourceDock->isHidden() && second->toolBox->isVisible());
    assert(!UiScale::settings().contains("workspace/source"));
    assert(UiScale::settings().value("general/closeToTray").toBool());
    assert(UiScale::settings().value("updates/automatic").toBool());
    tabs->setCurrentWidget(first);
    QApplication::processEvents();
    assert(first->verilogSourceDock->isHidden() && first->toolBox->isHidden());
    first->findChild<QAction *>("panel_source")->trigger();
    assert(first->verilogSourceDock->isVisible());
    assert(first->view->transform() == canvas);
    code->undo();
    assert(first->verilogSourceContent() == source);
    code->redo();
    assert(first->verilogSourceContent() == source + "// edited\n");
    saveSource(first, dir.filePath("edited.v"));
    first->findChild<QAction *>("resetWorkspace")->trigger();
    checkDesignWorkspaces();
    checkWelcomePage();
    checkCanvasResize();
    checkSchematicResize();
    checkWindowControls(host);
}
