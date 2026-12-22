#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"

#include <QApplication>
#include <QFileDialog>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>
#include <tuple>

namespace
{
using Type = CellType;
using Cells = QMap<QPair<int, int>, std::tuple<Type, int, QString>>;

Cells cells(const MainWindow &editor)
{
    Cells result;
    auto add = [&](int x, int y, Type type, int phase, const QString &name) {
        assert(!result.contains({x, y}));
        const bool pin = type == Type::InputCell || type == Type::OutputCell;
        result.insert({x, y}, {type, phase, pin ? name : QString()});
    };
    if (editor.scene->usesFastCells()) {
        for (const auto &cell : editor.scene->fastCellsByLayer().first())
            add(cell.x, cell.y, cell.type, cell.phase, cell.name);
    } else {
        for (auto *item : editor.layers.first()) {
            auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
            assert(cell);
            add(qRound(item->x()), qRound(item->y()), cell->getCellType(), simon::timezone(*cell),
                QString::fromStdString(simon::name(*cell)));
        }
    }
    return result;
}

void place(MainWindow &editor, int x, int y)
{
    QGraphicsSceneMouseEvent event(QEvent::GraphicsSceneMousePress);
    event.setButton(Qt::LeftButton);
    event.setButtons(Qt::LeftButton);
    event.setScenePos({qreal(x), qreal(y)});
    QApplication::sendEvent(editor.scene, &event);
    QApplication::processEvents();
}

void checkCanvas()
{
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    auto *editor = host.findChild<MainWindow *>();
    editor->disableStartupRestore();
    host.resize(1366, 768);
    host.show();
    editor->enterManualDesign();
    editor->toolBox->setCurrentWidget(editor->toolBox->findChild<QWidget *>("qcaTiles"));
    editor->findChild<QToolButton *>("tileAnd")->click();
    editor->findChild<QCheckBox *>("tilePins")->click();
    auto *view = editor->view;
    view->setCellGridVisible(true);
    QApplication::processEvents();
    view->setCanvasScale(1.65, view->viewport()->rect().center());
    view->centerOn(5040, 4040);
    auto mouse = [&](QEvent::Type type, QPointF pos) {
        const bool move = type == QEvent::MouseMove;
        QMouseEvent event(type, view->mapFromScene(pos), move ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &event);
        QApplication::processEvents();
    };
    auto key = [&](int code) {
        QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
        QApplication::sendEvent(view, &event);
    };
    const QPointF gate(4940, 4040);
    mouse(QEvent::MouseMove, gate);
    assert(!editor->isWindowModified() && cells(*editor).isEmpty());
    mouse(QEvent::MouseButtonPress, gate);
    mouse(QEvent::MouseButtonRelease, gate);
    assert(cells(*editor).size() == 9);
    // Moving off the newly placed gate should leave its appearance unchanged.
    // Returning to it must show the collision warning for a second placement.
    const auto gateImage = [&] {
        return view->viewport()->grab(view->mapFromScene(editor->scene->clockZoneRectAt(gate)).boundingRect())
            .toImage();
    };
    const auto justPlaced = gateImage();
    mouse(QEvent::MouseMove, gate + QPointF(200, 0));
    assert(gateImage() == justPlaced);
    mouse(QEvent::MouseMove, gate);
    assert(gateImage() != justPlaced);
    key(Qt::Key_R);
    key(Qt::Key_F);
    assert(editor->findChild<QToolButton *>("tileMirror")->isChecked());
    for (const auto &site : editor->scene->tileSites())
        if (site.type == Type::FixedCell_0)
            assert(site.offset == QPoint(-2, 0));
    mouse(QEvent::MouseMove, gate + QPointF(200, 0));
    if (const auto path = qEnvironmentVariable("IFCN_TILE_SCREENSHOT"); !path.isEmpty()) {
        if (!host.grab().save(path))
            qFatal("Cannot save screenshot");
    }
    key(Qt::Key_Escape);
    assert(editor->selectModeButton->isChecked() && editor->scene->tileSites().isEmpty());
    assert(cells(*editor).size() == 9);
}

void checkTiles(bool fast, const QString &path)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1200, 760);
    editor.show();
    editor.enterManualDesign();
    QApplication::processEvents();
    if (fast) {
        editor.scene->beginFastRenderBuild(1);
        editor.scene->addFastClock(40, 40, 2);
        editor.scene->finalizeFastRenderBuild();
    } else {
        editor.scene->restoreClockRegions({{40, 40, 2}});
    }
    editor.scene->setCurrentClockIndex(1);
    editor.pushUndoSnapshot();

    auto *tabs = editor.toolBox;
    auto *tiles = tabs->findChild<QWidget *>("qcaTiles");
    assert(tiles && tabs->indexOf(tiles) >= 0);
    auto use = [&](const char *name) {
        tabs->setCurrentWidget(tiles);
        auto *button = tiles->findChild<QToolButton *>(name);
        if (!button || !button->isEnabled())
            qFatal("Unavailable tile button %s", name);
        button->click();
    };
    auto normal = [&](int x, int y) {
        tabs->setCurrentIndex(0);
        editor.buttonGroup->button(int(Type::NormalCell))->click();
        place(editor, x, y);
    };
    auto history = [&](const char *name) {
        auto *action = editor.findChild<QAction *>(name);
        assert(action && action->isEnabled());
        action->trigger();
        QApplication::processEvents();
        assert(editor.scene->usesFastCells() == fast);
    };
    auto expect = [&](int x, int y, Type type) {
        const auto all = cells(editor);
        auto it = all.constFind({x, y});
        if (it == all.cend() || std::get<0>(*it) != type)
            qFatal("Unexpected tile site at (%d, %d), fast=%d", x, y, fast);
    };

    use("tileAnd");
    auto *pins = tiles->findChild<QCheckBox *>("tilePins");
    assert(pins && !pins->isChecked());
    editor.scene->setFastLayerVisible(0, false);
    place(editor, 40, 40);
    assert(cells(editor).isEmpty());
    editor.scene->setFastLayerVisible(0, true);
    editor.scene->setClockGridVisible(false);
    place(editor, 12, 72); // Off center, inside the zone centered at (40, 40).
    const auto gate = cells(editor);
    assert(gate.size() == 9 && editor.isWindowModified());
    for (int i = 0; i <= 80; i += 20) {
        expect(i, 40, Type::NormalCell);
        expect(40, i, i ? Type::NormalCell : Type::FixedCell_0);
    }
    for (const auto &cell : gate)
        assert(std::get<1>(cell) == 2);
    place(editor, 40, 40);
    assert(cells(editor) == gate);
    history("editUndo");
    assert(cells(editor).isEmpty());
    history("editRedo");
    assert(cells(editor) == gate);

    // An occupied endpoint must reject the whole tile, including its free center.
    normal(180, 40);
    const auto blocked = cells(editor);
    assert(blocked.size() == 10);
    expect(180, 40, Type::NormalCell);
    use("tileAnd");
    place(editor, 140, 40);
    assert(cells(editor) == blocked);
    history("editUndo");
    assert(cells(editor) == gate);

    pins->click();
    place(editor, 140, 40);
    expect(100, 40, Type::InputCell);
    expect(140, 80, Type::InputCell);
    expect(180, 40, Type::OutputCell);
    expect(140, 0, Type::FixedCell_0);
    const auto beforeSave = cells(editor);
    assert(beforeSave.size() == 18);
    QTimer::singleShot(0, [path] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        dialog->selectFile(path);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    QMetaObject::invokeMethod(&editor, "slotSaveAs");
    assert(editor.currentFilePath() == path && !editor.isWindowModified());
    MainWindow reopened;
    reopened.disableStartupRestore();
    reopened.loadFile(path, false);
    assert(cells(reopened) == beforeSave);

    use("tileRotate");
    place(editor, 240, 40);
    expect(280, 40, Type::FixedCell_0);
    expect(240, 80, Type::OutputCell);
    expect(240, 0, Type::InputCell);
    use("tileMirror"); // Mirror vertically before applying the clockwise rotation.
    const auto rotated = cells(editor);
    place(editor, 340, 40);
    assert(cells(editor) == rotated); // Fixed cells at (280,40) and (300,40) would touch.
    place(editor, 440, 40);
    expect(400, 40, Type::FixedCell_0);
    expect(440, 80, Type::OutputCell);
    expect(480, 40, Type::InputCell);
    if (fast)
        return;

    use("tileMirror");
    for (int i = 0; i < 3; ++i)
        use("tileRotate");
    normal(40, 140);
    const auto filledGap = cells(editor);
    expect(40, 140, Type::NormalCell);
    use("tileNot");
    place(editor, 40, 140);
    assert(cells(editor) == filledGap); // The inverter needs its empty center to stay empty.
    history("editUndo");
    place(editor, 40, 140);
    expect(0, 140, Type::InputCell);
    expect(80, 140, Type::OutputCell);
    assert(!cells(editor).contains({40, 140})); // Deliberate inverter gap.
    pins->click();
    use("tileInput");
    place(editor, 140, 140);
    use("tileWire");
    place(editor, 240, 140);
    use("tileOutput");
    place(editor, 340, 140);
    expect(140, 140, Type::InputCell);
    for (int x = 160; x < 340; x += 20)
        expect(x, 140, Type::NormalCell);
    expect(340, 140, Type::OutputCell);
}
} // namespace

int main(int argc, char **argv)
{
    QTemporaryDir work;
    assert(work.isValid());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("XDG_CONFIG_HOME", work.path().toUtf8());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    QStandardPaths::setTestModeEnabled(true);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    if (qEnvironmentVariableIsSet("IFCN_TILE_ZH")) {
        UiScale::settings().setValue("appearance/language", "zh_CN");
        UiScale::settings().setValue("appearance/theme", "light");
        UiScale::settings().setValue("appearance/zoom", 140);
    }
    UiScale::initialize();
    checkCanvas();
    checkTiles(false, work.filePath("manual.qca"));
    checkTiles(true, work.filePath("fast.qca"));
}
