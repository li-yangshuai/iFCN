#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"

#include <QApplication>
#include <QClipboard>
#include <QFileDialog>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QPlainTextEdit>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>

namespace {
QAction *action(MainWindow *editor, const char *name)
{
    auto *found = editor->findChild<QAction *>(name);
    assert(found);
    return found;
}

void click(MainWindow *editor, const char *name)
{
    auto *command = action(editor, name);
    auto *bar = editor->findChild<QToolBar *>("workspaceToolBar");
    assert(bar && command->isEnabled());
    if (command->objectName() == "editUndo" || command->objectName() == "editRedo") {
        auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(command));
        assert(button && button->isVisible() && button->isEnabled());
        button->click();
    } else {
        assert(!bar->actions().contains(command));
        QMenu *edit = nullptr;
        for (auto *menu : editor->findChildren<QMenu *>())
            if (menu->title().remove('&') == "Edit") edit = menu;
        assert(edit && edit->actions().contains(command) && command->isVisible());
        command->trigger();
    }
    QApplication::processEvents();
}

void shortcut(QWidget *target, int key, Qt::KeyboardModifiers modifiers = Qt::ControlModifier)
{
    target->setFocus();
    QApplication::processEvents();
    assert(target->hasFocus());
    for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent event(type, key, modifiers);
        QApplication::sendEvent(target, &event);
    }
    QApplication::processEvents();
}

void insert(MainWindow *editor, int x, int y)
{
    editor->insertModeButton->click();
    auto *scene = editor->scene;
    scene->setItemType(CellType::NormalCell);
    QGraphicsSceneMouseEvent event(QEvent::GraphicsSceneMousePress);
    event.setScenePos(QPointF(x, y));
    event.setButton(Qt::LeftButton);
    event.setButtons(Qt::LeftButton);
    QApplication::sendEvent(scene, &event);
    editor->selectModeButton->click();
    editor->view->setFocus();
    QApplication::processEvents();
}

int fastCount(const MainWindow *editor)
{
    int count = 0;
    for (const auto &layer : editor->scene->fastCellsByLayer()) count += layer.size();
    return count;
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid() && argc == 2);
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    UiScale::initialize();
    TabbedMainWindow host;
    auto *editor = host.findChild<MainWindow *>();
    editor->disableStartupRestore();
    host.resize(1360, 830);
    host.show();
    host.activateWindow();
    editor->view->setFocus();
    app.processEvents();
    for (const char *name : {"editCopy", "editCut", "editPaste", "editDelete", "editUndo", "editRedo"})
        assert(!action(editor, name)->isEnabled());

    insert(editor, 100, 100);
    insert(editor, 120, 100);
    insert(editor, 140, 120); // Obstruct only the second cell's first paste destination.
    assert(editor->layers.at(0).size() == 3);
    editor->layers[0][0]->setSelected(true);
    editor->layers[0][1]->setSelected(true);
    click(editor, "editCopy");
    click(editor, "editPaste");
    auto &layer = editor->layers[0];
    assert(layer.size() == 5);
    assert(layer[3]->pos() == QPointF(140, 140));
    assert(layer[4]->pos() == QPointF(160, 140));
    click(editor, "editCut");
    assert(editor->layers[0].size() == 3 && !action(editor, "editDelete")->isEnabled());
    shortcut(editor->view, Qt::Key_Z);
    assert(editor->layers[0].size() == 5);
    shortcut(editor->view, Qt::Key_Y);
    assert(editor->layers[0].size() == 3);
    editor->layers[0][0]->setSelected(true);
    shortcut(editor->view, Qt::Key_Delete, Qt::NoModifier);
    assert(editor->layers[0].size() == 2);
    click(editor, "editUndo");
    assert(editor->layers[0].size() == 3);

    // A source selection takes precedence over a still selected cell.
    editor->layers[0][0]->setSelected(true);
    action(editor, "panel_source")->trigger();
    auto *code = editor->verilogSourceEditor;
    assert(code->isVisible());
    code->setPlainText("wire a;");
    code->setFocus();
    code->selectAll();
    app.processEvents();
    assert(!action(editor, "editUndo")->isEnabled());
    click(editor, "editCopy");
    assert(app.clipboard()->text() == "wire a;");
    click(editor, "editCut");
    assert(code->toPlainText().isEmpty());
    click(editor, "editUndo");
    assert(code->toPlainText() == "wire a;");
    click(editor, "editRedo");
    click(editor, "editPaste");
    assert(code->toPlainText() == "wire a;");
    code->selectAll();
    click(editor, "editDelete");
    assert(code->toPlainText().isEmpty());
    shortcut(code, Qt::Key_Z);
    assert(code->toPlainText() == "wire a;" && editor->layers[0].size() == 3);

    // Layer commands must return Undo to the layout even with source focus.
    assert(code->hasFocus());
    auto *workspace = editor->findChild<QToolBar *>("workspaceToolBar");
    auto *add = qobject_cast<QToolButton *>(workspace->widgetForAction(action(editor, "addCellLayer")));
    auto *remove = qobject_cast<QToolButton *>(workspace->widgetForAction(action(editor, "deleteCellLayer")));
    assert(add && remove && add->isVisible() && remove->isVisible() && !remove->isEnabled());
    add->click();
    assert(editor->layers.size() == 2 && editor->layerComboBox->currentIndex() == 1);
    assert(!action(editor, "editRedo")->isEnabled() && remove->isEnabled());
    click(editor, "editUndo");
    assert(editor->layers.size() == 1 && code->toPlainText() == "wire a;");
    click(editor, "editRedo");
    editor->layerComboBox->setCurrentIndex(1);
    editor->layerComboBox->GetItem(1)->setCheckState(Qt::Unchecked);
    assert(!action(editor, "editPaste")->isEnabled());
    editor->layerComboBox->GetItem(1)->setCheckState(Qt::Checked);
    click(editor, "editPaste");
    assert(editor->layers[0].size() == 3 && editor->layers[1].size() == 2);
    click(editor, "editCopy"); // Paste into layer zero of a different tab below.
    code->setFocus();
    app.processEvents();
    remove->click();
    assert(editor->layers.size() == 1 && !remove->isEnabled());
    click(editor, "editUndo");
    assert(editor->layers.size() == 2 && editor->layers[1].size() == 2);
    assert(code->toPlainText() == "wire a;");
    click(editor, "editRedo");
    assert(editor->layers.size() == 1);

    const auto input = dir.filePath("edited.ifcn");
    if (!QFile::copy(QString::fromLocal8Bit(argv[1]), input)) qFatal("Cannot prepare the mapping fixture");
    auto *mapped = host.openFileInNewTab(input, true);
    mapped->view->setFocus();
    app.processEvents();
    assert(mapped->scene->hasFastRender());
    const int original = fastCount(mapped);
    const auto clocks = mapped->scene->clockRegions().size();
    assert(original > 0 && clocks > 0 && !action(mapped, "editUndo")->isEnabled());
    // Paste from the first tab, then undo without touching its history.
    shortcut(mapped->view, Qt::Key_V);
    assert(fastCount(mapped) == original + 2 && mapped->scene->selectedItems().size() == 2);
    const auto phase = (mapped->clockComboBox->currentIndex() + 1) % 4;
    mapped->clockComboBox->setCurrentIndex(phase);
    for (const auto *item : mapped->scene->selectedItems()) {
        const auto index = item->data(QCADScene::FastIndexRole).toInt();
        assert(mapped->scene->fastCellsByLayer()[0][index].phase == phase);
    }
    click(mapped, "editDelete");
    assert(fastCount(mapped) == original);
    click(mapped, "editUndo");
    assert(fastCount(mapped) == original + 2);
    click(mapped, "editUndo"); // Clock change
    assert(fastCount(mapped) == original + 2);
    click(mapped, "editUndo");
    assert(fastCount(mapped) == original && mapped->scene->clockRegions().size() == clocks);
    click(mapped, "editRedo");
    assert(fastCount(mapped) == original + 2);
    insert(mapped, 5000, 4000);
    assert(fastCount(mapped) == original + 3 && !action(mapped, "editRedo")->isEnabled());

    const auto file = dir.filePath("edited.qca");
    QTimer::singleShot(0, [file] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        dialog->selectFile(file);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    QKeyEvent save(QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
    QApplication::sendEvent(mapped->view, &save);
    assert(QFile::exists(file) && !mapped->isWindowModified());
    click(mapped, "editUndo");
    assert(mapped->isWindowModified() && fastCount(mapped) == original + 2);
    click(mapped, "editRedo");
    assert(!mapped->isWindowModified());
    auto *loaded = host.openFileInNewTab(file);
    int count = 0;
    for (const auto &cells : loaded->layers) count += cells.size();
    assert(count == original + 3 && editor->layers[0].size() == 3);
}
