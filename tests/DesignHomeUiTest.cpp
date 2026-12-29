#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/molecular/MolecularEditor.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QToolButton>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QToolBar>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>

namespace
{
void check(bool ok, const char *why)
{
    if (!ok)
        qFatal("%s", why);
}

void settle()
{
    qApp->processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    qApp->processEvents();
}

QAction *homeAction(const QList<QAction *> &actions)
{
    for (auto *action : actions) {
        if (action->objectName() == "showDesignHome")
            return action;
        if (auto *menu = action->menu())
            if (auto *found = homeAction(menu->actions()))
                return found;
    }
    return nullptr;
}

QPushButton *button(QWidget *home, const char *name)
{
    auto *control = home->findChild<QPushButton *>(name);
    if (!control || !control->isEnabled() || control->visibleRegion().isEmpty())
        qFatal("Missing or inaccessible home button: %s", name);
    return control;
}

void checkFileCommands(TabbedMainWindow &host, QMainWindow *editor)
{
    auto *file = host.menuBar()->actions().first()->menu();
    check(file && file->title().remove('&') == "File", "Missing File menu");
    auto commands = file->actions();
    for (auto *action : file->actions())
        if (action->menu())
            commands += action->menu()->actions();
    for (auto key : {QKeySequence::New, QKeySequence::Open, QKeySequence::Save}) {
        const auto hasKey = [key](const QAction *action) {
            return action->shortcuts().contains(QKeySequence(key));
        };
        check(std::any_of(commands.cbegin(), commands.cend(), hasKey), "Missing File shortcut");
        for (auto *bar : editor->findChildren<QToolBar *>(QString(), Qt::FindDirectChildrenOnly))
            for (auto *action : bar->actions())
                check(!hasKey(action), "File command duplicated in toolbar");
    }
}

void checkPreferences(TabbedMainWindow &host, QMainWindow *editor, const QString &panel = {})
{
    const auto menus = host.menuBar()->actions();
    auto *edit = menus.value(1) ? menus.at(1)->menu() : nullptr;
    auto *action = editor->findChild<QAction *>("preferences");
    check(edit && edit->title().remove('&') == "Edit" && action && edit->actions().contains(action),
          "Missing Edit > Preferences");
    check(!menus.first()->menu()->actions().contains(action), "Preferences still in File");
    check(action->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_Comma), "Missing Preferences shortcut");

    // The tab bar belongs to the host, outside every individual editor.
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    host.activateWindow();
    tabs->setFocus();
    settle();
    bool opened = false;
    QTimer::singleShot(0, editor, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        check(dialog && dialog->objectName() == "preferencesDialog" && dialog->parentWidget() == editor,
              "Preferences shortcut targeted an inactive document");
        opened = true;
        auto checks = dialog->findChildren<QCheckBox *>();
        auto *updates = dialog->findChild<QCheckBox *>("automaticUpdates");
        check(updates && checks.removeOne(updates), "Missing automatic update preference");
        auto *tray = dialog->findChild<QCheckBox *>("closeToTray");
        check(tray && checks.removeOne(tray), "Missing close-to-tray preference");
        if (panel.isEmpty()) {
            check(checks.isEmpty(), "Start page offered editor panels");
        } else {
            auto *option = dialog->findChild<QCheckBox *>("show_" + panel);
            check(option && option->isChecked(), "Missing or unexpectedly hidden editor panel");
            if (panel == "molecularInspector" || panel == "array32Inspector")
                check(checks.size() == 1, "Unrelated workspace panels in Preferences");
            if (panel == "molecularInspector") {
                option->setChecked(false);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                return;
            }
        }
        dialog->reject();
    });
    QKeyEvent key(QEvent::KeyPress, Qt::Key_Comma, Qt::ControlModifier);
    QApplication::sendEvent(tabs, &key);
    check(opened, "Ctrl+, did not open Preferences");
    settle();
}

void checkLiveLanguage(TabbedMainWindow &host, QMainWindow *home, MolecularEditor *mol)
{
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    auto *chatSend = host.findChild<QPushButton *>("chatSend");
    check(chatSend && !chatSend->isVisible(), "FCN chat leaked onto home");
    auto *start = mol->findChild<QAction *>("showDesignHome");
    auto *adaptive = mol->findChild<QAction *>("molecularAdaptiveSimulation");
    auto *simulation = mol->findChild<QAction *>("molecularSimulation");
    auto *openMol = home->findChild<QPushButton *>("homeMolFCN");
    auto *status = mol->findChild<QLabel *>("molecularStatus");
    const auto origin = mol->layoutData().tiles.front().origin;
    const auto location = QString("(%1, %2)").arg(origin.x()).arg(origin.y());
    mol->place("bus_horizontal_dx", origin - QPoint(10, 0));
    check(status && status->toolTip().contains("Unbalanced input timing"), "Missing timing warning");
    const auto fileName = tabs->tabText(2);
    const auto filePath = mol->documentName();
    const auto count = tabs->count();
    // A file or user label can equal a translation key. Only UI strings should change.
    QLabel userText(QStringLiteral("Start"), home);
    check(start && simulation && adaptive && openMol, "Missing workbench controls");
    QTimer::singleShot(0, home, [&] {
        auto *dialog = QApplication::activeModalWidget();
        auto *language = dialog->findChild<QComboBox *>("interfaceLanguage");
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        for (bool zh : {true, false, true, false}) {
            language->setCurrentIndex(language->findData(zh ? "zh_CN" : "en"));
            buttons->button(QDialogButtonBox::Apply)->click();
            settle();
            check(dialog->isVisible() && dialog->windowTitle() == (zh ? "偏好设置" : "Preferences"),
                  "Preferences failed to refresh after Apply");
            check(host.menuBar()->actions().first()->text() == (zh ? "文件(&F)" : "&File"), "Stale shared menu");
            check(openMol->text() == (zh ? "新建 MolFCN 设计" : "New MolFCN Design"), "Stale home button");
            check(tabs->tabText(0) == (zh ? "首页" : "Start") && start->text() == (zh ? "首页" : "Start Page"),
                  "Two different translations did not round-trip");
            check(tabs->tabText(1) == (zh ? "未命名 · FCN" : "Untitled · FCN"), "Stale FCN tab");
            check(tabs->tabText(3) == (zh ? "未命名 · MolFCN FPGA" : "Untitled · MolFCN FPGA"), "Stale FPGA tab");
            check(chatSend->text() == (zh ? "发送" : "Send") && !chatSend->isVisible(),
                  "Inactive ChatFCN panel did not follow the current language");
            check(adaptive->iconText() == "PULSE" &&
                      adaptive->text() == (zh ? "PULSE 仿真…" : "PULSE Simulation…"),
                  "Stale PULSE action");
            check(simulation->text() == (zh ? "分子仿真…" : "Molecular Simulation…"), "Stale MolFCN menu");
            check(status->toolTip().contains(zh ? "输入时序不平衡" : "Unbalanced input timing") &&
                      status->toolTip().contains(location), "Stale or incomplete timing warning");
            check(userText.text() == "Start" && tabs->tabText(2) == fileName && mol->documentName() == filePath &&
                  mol->isWindowModified() && mol->layoutData().tiles.size() == 2 &&
                  tabs->count() == count && tabs->currentIndex() == 0,
                  "Language switch changed the open design, its label or active tab");
        }
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    home->findChild<QAction *>("preferences")->trigger();
    for (auto *action : mol->findChildren<QAction *>())
        if (action->shortcut() == QKeySequence::Undo)
            action->trigger();
    check(!mol->isWindowModified() && mol->layoutData().tiles.size() == 1, "Language switch lost undo state");
}

void checkSizes(TabbedMainWindow &host, QWidget *home)
{
    const auto directory = qEnvironmentVariable("IFCN_HOME_SCREENSHOTS");
    if (!directory.isEmpty())
        check(QDir().mkpath(directory), "Cannot create home screenshot directory.");
    for (const QSize size :
         {QSize(1600, 900), QSize(1366, 768), QSize(1024, 600), QSize(640, 480), QSize(480, 320)}) {
        host.resize(size);
        settle();
        check(host.size() == size, "The home page imposed a larger minimum window size.");
        auto *fcn = button(home, "homeFCN");
        auto *mol = button(home, "homeMolFCN");
        const auto pixels = UiScale::workspaceFont(UiScale::workspacePercent(home->size())).pixelSize();
        check(fcn->font().pixelSize() == pixels && mol->font().pixelSize() == pixels,
              "Home buttons did not follow the workspace font.");
        for (auto *summary : home->findChildren<QLabel *>("familySummary"))
            check(summary->font().pixelSize() == pixels, "Home description font does not match its buttons.");
        const QRect first(fcn->mapTo(home, {}), fcn->size());
        const QRect second(mol->mapTo(home, {}), mol->size());
        check(!first.intersects(second), "FCN and MolFCN entry points overlap.");
        if (!directory.isEmpty()) {
            const auto name = QString("home-%1x%2.png").arg(size.width()).arg(size.height());
            check(host.grab().save(QDir(directory).filePath(name)), "Cannot save a home screenshot.");
        }
    }
    host.resize(1366, 768);
    settle();
}
} // namespace

int main(int argc, char **argv)
{
    QTemporaryDir work;
    check(work.isValid(), "Missing temporary test directory.");
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("XDG_CONFIG_HOME", work.path().toUtf8());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    QApplication app(argc, argv);
    app.setOrganizationName("iFCN-tests");
    app.setApplicationName("DesignHome");
    app.setStyle("Fusion");
    UiScale::initialize();

    TabbedMainWindow host(TabbedMainWindow::InitialPage::Home);
    host.show();
    settle();
    auto *pages = qobject_cast<QStackedWidget *>(host.centralWidget());
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    check(pages && tabs && tabs->count() == 1 && tabs->currentIndex() == 0, "Expected home as the sole tab.");
    auto *home = qobject_cast<QMainWindow *>(pages->currentWidget());
    check(home && home->objectName() == "designHome" && home->isVisible(), "No active design home.");
    check(!host.findChild<MainWindow *>(), "QCA tools were created at startup.");
    auto title = host.windowTitle();
    check(title.contains("MolFCN") && title.remove("MolFCN").contains("FCN"),
          "Missing technology names in title.");
    checkSizes(host, home);
    checkPreferences(host, home);
    button(home, "homeOpen"); // Do not enter the native file dialog.

    const auto expectHome = [&](int count) {
        settle();
        check(tabs->count() == count && tabs->currentIndex() == 0 && pages->currentWidget() == home,
              "Home duplicated or lost its original tab.");
        check(host.menuBar()->font().pixelSize() == tabs->font().pixelSize() - 1,
              "Home menu font was not restored.");
    };
    const auto launch = [&](const char *name) {
        const int before = tabs->count();
        button(home, name)->click();
        settle();
        check(tabs->count() == before + 1 && pages->currentWidget() != home && !home->isVisible(),
              "A home button did not open its own document.");
        check(host.menuBar()->font().pixelSize() == tabs->font().pixelSize(),
              "Home menu font carried over to an editor.");
        return pages->currentWidget();
    };
    const auto returnHome = [&] {
        const int count = tabs->count();
        auto *action = homeAction(host.menuBar()->actions());
        check(action && action->isEnabled() && action->isVisible(),
              "The active editor has no home menu action.");
        action->trigger();
        expectHome(count);
    };

    host.openHome();
    expectHome(1);
    auto *fcn = qobject_cast<MainWindow *>(launch("homeFCN"));
    check(fcn, "FCN did not open the layout editor.");
    checkFileCommands(host, fcn);
    checkPreferences(host, fcn, "workspace");
    auto *panel = fcn->findChild<QWidget *>("layoutInfoPanel");
    check(panel, "Missing FCN inspector");
    auto *detach = panel->findChild<QToolButton *>("floatPanel");
    check(detach, "Missing detach button");
    detach->click();
    settle();
    auto *detached = panel->window();
    check(detached != &host && detached->isVisible(), "Could not detach the inspector");
    auto *chat = fcn->findChild<QAction *>("panel_chatfcn");
    check(chat, "Missing ChatFCN action");
    chat->trigger();
    settle();
    auto *sidebar = fcn->findChild<QWidget *>("chatFcnDock");
    check(sidebar && sidebar->isVisible(), "ChatFCN could not open with a detached inspector");
    returnHome();
    check(!detached->isVisible() && !sidebar->isVisible() && !fcn->isVisible(), "QCA controls leaked onto home");
    tabs->setCurrentIndex(1);
    settle();
    check(detached->isVisible() && sidebar->isVisible(), "FCN panels not restored on their own tab");
    returnHome();
    auto *manual = qobject_cast<MainWindow *>(launch("homeManual"));
    check(manual && !manual->findChild<QWidget *>("startPanel")->isVisible(),
          "Manual QCA shortcut did not start on the canvas");
    tabs->tabCloseRequested(tabs->currentIndex());
    host.openHome();
    expectHome(2);
    auto *mol = qobject_cast<MolecularEditor *>(launch("homeMolFCN"));
    check(mol && mol->layoutData().sites.isEmpty(), "MolFCN did not start an empty molecular document.");
    checkFileCommands(host, mol);
    checkPreferences(host, mol, "molecularInspector");
    check(!detached->isVisible(), "FCN inspector leaked onto MolFCN");
    mol->place("0_AND_dw", {0, 0});
    const auto path = QFileInfo(work.filePath("AND & test.molfcn")).absoluteFilePath();
    check(mol->layoutData().tiles.size() == 1 && mol->saveAs(path), "Cannot save a molecular fixture.");
    returnHome();

    // Close the saved page so the recent entry must really reload the file.
    tabs->tabCloseRequested(2);
    expectHome(2);
    QPushButton *recent = nullptr;
    for (auto *entry : home->findChildren<QPushButton *>("homeRecent"))
        if (entry->property("path").toString() == path && !entry->visibleRegion().isEmpty())
            recent = entry;
    check(recent && recent->isEnabled(), "Saved molecular project is missing from recent designs.");
    recent->click();
    settle();
    auto *reopened = qobject_cast<MolecularEditor *>(pages->currentWidget());
    check(tabs->count() == 3 && reopened && reopened->documentName() == path &&
              reopened->layoutData().tiles.size() == 1 && reopened->layoutData().tiles.first().id == "0_AND_dw",
          "Recent project opened in the wrong editor or lost its circuit.");
    auto *inspector = reopened->findChild<QAction *>("panel_molecularInspector");
    check(inspector && !inspector->isChecked(), "Molecular inspector preference was lost on reopen");
    returnHome();

    auto *array = qobject_cast<Array32Editor *>(launch("homeArray32"));
    check(array, "FPGA did not open the Array32 editor.");
    checkFileCommands(host, array);
    checkPreferences(host, array, "array32Inspector");
    returnHome();
    checkLiveLanguage(host, home, reopened);
    checkPreferences(host, home);
    auto *example = qobject_cast<MolecularEditor *>(launch("homeSwitch"));
    check(example && !example->layoutData().sites.isEmpty(), "The switch example opened an empty document.");
    returnHome();
    for (int last = tabs->count() - 1; last > 0; --last) {
        tabs->tabCloseRequested(last);
        expectHome(last);
    }
    tabs->tabCloseRequested(0);
    settle();
    check(tabs->count() == 1 && tabs->currentIndex() == 0 && pages->currentWidget() &&
              pages->currentWidget()->objectName() == "designHome",
          "Closing the final tab did not restore home.");
    button(pages->currentWidget(), "homeFCN");
    button(pages->currentWidget(), "homeMolFCN");
    return 0;
}
