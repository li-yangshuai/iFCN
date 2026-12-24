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
#include <QWheelEvent>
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

void checkSmallScaleRoutes()
{
    QCADScene scene;
    scene.setEditMode(EditMode::DragScene);
    scene.beginFastRenderBuild(2);
    for (int x = 100; x <= 700; x += 20) {
        scene.addFastCell(x, 200, 0, 0, Type::NormalCell);
        scene.addFastCell(x, 600, 1, 1, Type::NormalCell);
    }
    const auto overview = [&] {
        QImage image(32, 32, QImage::Format_ARGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        scene.render(&painter, image.rect(), QRectF(0, 0, 800, 800));
        painter.end();
        return image;
    };
    // At 4% both routes occupy the same spatial bucket. The gap must stay clear.
    const auto both = overview();
    for (int x = 5; x < 28; ++x) {
        assert(both.pixelColor(x, 8) != Qt::white && both.pixelColor(x, 24) != Qt::white);
        assert(both.pixelColor(x, 16) == Qt::white);
    }
    // Moving a point and restoring it must update the batched route geometry.
    scene.updateFastCellPosition(0, 0, 400, 400);
    assert(overview().pixelColor(16, 16) != Qt::white);
    scene.updateFastCellPosition(0, 0, 100, 200);
    assert(overview() == both);
    const auto before = scene.fastCellsByLayer().first();
    assert(scene.addFastCell(400, 400, 0, 0, Type::NormalCell));
    assert(overview().pixelColor(16, 16) != Qt::white);
    assert(scene.undoFastInsertion(0, before));
    assert(overview() == both);
    scene.setFastLayerVisible(1, false);
    const auto main = overview();
    assert(main.pixelColor(16, 8) == both.pixelColor(16, 8));
    assert(main.pixelColor(16, 24) == Qt::white);

    // A pan may expose only the left edge of a site in the next bin.
    assert(scene.addFastCell(800, 400, 0, 0, Type::NormalCell));
    QImage strip(5, 20, QImage::Format_ARGB32);
    strip.fill(Qt::white);
    QPainter painter(&strip);
    scene.render(&painter, strip.rect(), QRectF(792, 390, 5, 20));
    painter.end();
    assert(strip.pixelColor(2, 10) != Qt::white);
}

void checkPhaseRendering()
{
    const QColor body[] = {PARSE_0, PARSE_1, PARSE_2, PARSE_3};
    const QColor zone[] = {CLOCK_ZONE_0, CLOCK_ZONE_1, CLOCK_ZONE_2, CLOCK_ZONE_3};
    QCADScene scene;
    scene.setEditMode(EditMode::DragScene);
    scene.beginFastRenderBuild(2);
    for (int phase = 0; phase < 4; ++phase) {
        scene.addFastClock(50 + phase * 100, 50, phase);
        assert(scene.addFastCell(50 + phase * 100, 50, 0, phase, Type::NormalCell));
    }
    scene.finalizeFastRenderBuild();
    const auto render = [&](int pixels) {
        QImage image(4 * pixels, pixels, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        QPainter painter(&image);
        scene.render(&painter, image.rect(), QRectF(0, 0, 400, 100));
        painter.end();
        return image;
    };
    for (int pixels : {24, 72, 100, 150}) {
        const auto image = render(pixels);
        const int mid = pixels / 2;
        for (int phase = 0; phase < 4; ++phase) {
            const int x = phase * pixels + mid;
            assert(image.pixelColor(x, mid) == body[phase]);
            assert(image.pixelColor(x, pixels / 5) == zone[phase]);
            if (pixels < 65) continue;
            // A fractional scale must preserve the right and bottom outlines
            // and all four rings, including their outward-facing arcs.
            for (int dx : {-1, 1}) {
                for (int dy : {-1, 1}) {
                    const int r = qRound(0.045 * pixels);
                    int darkest = 255;
                    for (int i = r + 1; i <= qRound(0.079 * pixels); ++i) {
                        const QColor c = image.pixelColor(x + (dx < 0 ? -i - 1 : i),
                                                         mid + (dy < 0 ? -r - 1 : r));
                        darkest = qMin(darkest, c.value());
                    }
                    assert(darkest < body[phase].value() * 0.85);
                }
            }
        }
    }
    scene.updateFastCellPhase(0, 0, 3);
    assert(render(72).pixelColor(36, 36) == body[3]);
    assert(scene.addFastCell(50, 50, 1, 2, Type::NormalCell));
    assert(render(24).pixelColor(12, 12) == body[2]);
    scene.setFastLayerVisible(1, false);
    assert(render(24).pixelColor(12, 12) == body[3]);
}

void checkFixedGlyphs(MainWindow &editor)
{
    for (const auto type : {Type::FixedCell_0, Type::FixedCell_1}) {
        const bool high = type == Type::FixedCell_1;
        auto check = [high](const QImage &image) {
            assert(image.size() == QSize(120, 120));
            assert(image.pixelColor(60, 60) == Qt::white);
            for (int dy : {-1, 1}) {
                for (int dx : {-1, 1}) {
                    const QPoint center(60 + dx * 27, 60 + dy * 27);
                    const bool occupied = (dx != dy) == high;
                    assert(image.pixelColor(center) == (occupied ? Qt::black : Qt::white));
                    // The empty sites must still have black outlines.
                    assert(image.pixelColor(center + QPoint(0, 15)).lightness() < 100);
                }
            }
        };
        QCADCellItem icon(type);
        check(icon.image(0).toImage());
        assert(icon.image(0).toImage() == icon.image(3).toImage());

        const auto *tile = editor.findChild<QToolButton *>(high ? "tileOr" : "tileAnd");
        assert(tile);
        // Both unrotated 5x5 tiles have their fixed driver at the top center.
        check(tile->icon().pixmap(600, 600).toImage().copy(240, 0, 120, 120));
        const auto tiny = tile->icon().pixmap(40, 40).toImage().copy(16, 0, 8, 8);
        for (int y : {2, 5})
            for (int x : {2, 5})
                assert((tiny.pixelColor(x, y).lightness() < 128) == ((x != y) == high));

        for (bool fast : {false, true}) {
            QCADScene scene;
            scene.setEditMode(EditMode::DragScene);
            QCADCellItem *item = nullptr;
            if (fast) {
                scene.beginFastRenderBuild(1);
                assert(scene.addFastCell(100, 100, 0, 3, type));
            } else {
                item = new QCADCellItem(100, 100, 0, 1, type);
                scene.addItem(item);
                item->setPos(100, 100);
            }
            auto render = [&] {
                QImage image(120, 120, QImage::Format_ARGB32);
                image.fill(Qt::gray);
                QPainter painter(&image);
                scene.render(&painter, image.rect(), QRectF(90, 90, 20, 20));
                painter.end();
                return image;
            };
            check(render());
            if (item) {
                item->setSelected(true);
                const auto selected = render();
                check(selected);
                assert(selected.pixelColor(6, 60) == Qt::red);
            }
        }
    }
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
    checkFixedGlyphs(*editor);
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
    if (const auto path = qEnvironmentVariable("IFCN_FIXED_SCREENSHOT"); !path.isEmpty()) {
        editor->findChild<QToolButton *>("tileOr")->click();
        key(Qt::Key_F);
        for (int turn = 0; turn < 3; ++turn)
            key(Qt::Key_R);
        const auto other = gate + QPointF(200, 0);
        mouse(QEvent::MouseButtonPress, other);
        mouse(QEvent::MouseButtonRelease, other);
        key(Qt::Key_Escape);
        view->setCanvasScale(2.0, view->viewport()->rect().center());
        view->centerOn((gate + other) / 2);
        QApplication::processEvents();
        if (!host.grab().save(path))
            qFatal("Cannot save fixed-cell screenshot");
    }
}

void saveAs(MainWindow &editor, const QString &path)
{
    QTimer::singleShot(0, [path] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        dialog->selectFile(path);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    QMetaObject::invokeMethod(&editor, "slotSaveAs");
    assert(editor.currentFilePath() == path && !editor.isWindowModified());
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
    assert(tiles && tabs->indexOf(tiles) == 1);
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
    const auto declared = editor.scene->declaredTiles;
    assert(declared.size() == 1 && declared.first().kind == qca_tile::Kind::And);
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
    assert(cells(editor).isEmpty() && editor.scene->declaredTiles.isEmpty());
    history("editRedo");
    assert(cells(editor) == gate && editor.scene->declaredTiles == declared);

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
    saveAs(editor, path);
    MainWindow reopened;
    reopened.disableStartupRestore();
    reopened.loadFile(path, false);
    assert(cells(reopened) == beforeSave);
    assert(reopened.scene->declaredTiles == editor.scene->declaredTiles);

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

// Exercise the same edits both on plain cells and on the proxies of an
// imported layout. The four-way splitter needs its declaration to distinguish
// it from a majority gate after moving, copying or reopening the document.
void checkTileEdits(const QString &mapping, const QString &path)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1200, 760);
    editor.show();
    editor.enterManualDesign();
    if (!mapping.isEmpty()) editor.loadFile(mapping, false);
    QApplication::processEvents();
    auto *scene = editor.scene;
    assert(scene->usesFastCells() == !mapping.isEmpty());
    const auto command = [&](const char *name) {
        auto *action = editor.findChild<QAction *>(name);
        assert(action && action->isEnabled());
        action->trigger();
        QApplication::processEvents();
    };
    const auto drag = [&](int dx, int dy) {
        assert(scene->selectedItems().size() == 9);
        for (auto *item : scene->selectedItems()) item->moveBy(dx, dy);
        QGraphicsSceneMouseEvent release(QEvent::GraphicsSceneMouseRelease);
        release.setButton(Qt::LeftButton);
        QApplication::sendEvent(scene, &release);
        QApplication::processEvents();
    };
    const auto selectGate = [&](int x, int y) {
        scene->clearSelection();
        for (auto *item : scene->items(QRectF(x - 42, y - 42, 84, 84)))
            if (item->type() == QCADCellItem::Type) item->setSelected(true);
    };
    const auto before = cells(editor);
    editor.view->setCanvasScale(.82, editor.view->viewport()->rect().center());
    editor.view->centerOn(5040, 4040);
    editor.toolBox->setCurrentIndex(1);
    editor.findChild<QToolButton *>("tileFan3")->click();
    place(editor, 5040, 4040);
    assert(scene->declaredTiles.contains({0, 5040, 4040}));
    editor.selectModeButton->click();
    selectGate(5040, 4040);
    drag(100, 0);
    assert(scene->declaredTiles.size() == 1 && scene->declaredTiles.contains({0, 5140, 4040}));
    command("editUndo");
    assert(scene->declaredTiles.contains({0, 5040, 4040}));
    command("editRedo");
    selectGate(5140, 4040);
    command("editCopy");
    const int next = editor.layers.size();
    command("addCellLayer");
    command("editPaste");
    assert(scene->declaredTiles.contains({next, 5240, 4140}));
    command("deleteCellLayer");
    assert(scene->declaredTiles.size() == 1);
    command("editUndo");
    assert(scene->declaredTiles.contains({next, 5240, 4140}));
    command("editRedo");
    editor.layerComboBox->setCurrentIndex(0);

    // The corner of the next zone is occupied. Dragging must roll back,
    // and Paste must skip this zone without moving the unrelated cell.
    editor.toolBox->setCurrentIndex(0);
    editor.buttonGroup->button(int(Type::NormalCell))->click();
    place(editor, 5200, 4100);
    editor.selectModeButton->click();
    selectGate(5140, 4040);
    drag(100, 100);
    assert(scene->declaredTiles.contains({0, 5140, 4040}));
    command("editPaste");
    assert(scene->declaredTiles.size() == 2 && scene->declaredTiles.contains({0, 5340, 4240}));
    assert(cells(editor).contains({5200, 4100}));
    saveAs(editor, path);
    MainWindow reopened;
    reopened.disableStartupRestore();
    reopened.loadFile(path, false);
    assert(cells(reopened) == cells(editor));
    assert(reopened.scene->declaredTiles == scene->declaredTiles);
    command("editUndo");
    command("editUndo");
    selectGate(5140, 4040);
    command("editDelete");
    assert(cells(editor) == before && scene->declaredTiles.isEmpty());
}

void checkOverview(const QString &file)
{
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    auto *editor = host.findChild<MainWindow *>();
    editor->disableStartupRestore();
    host.resize(1792, 820);
    host.show();
    editor->enterManualDesign();
    auto *view = editor->view;
    auto *tabs = editor->toolBox;
    auto *tiles = tabs->findChild<QWidget *>("qcaTiles");
    tabs->setCurrentWidget(tiles);
    auto zoom = [&](qreal scale) {
        view->setCanvasScale(scale, view->viewport()->rect().center());
        QApplication::processEvents();
    };
    auto wheel = [&](int delta) {
        const auto pos = view->viewport()->rect().center();
        QWheelEvent event(pos, view->viewport()->mapToGlobal(pos), {}, {0, delta},
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view->viewport(), &event);
        QApplication::processEvents();
        assert(event.isAccepted());
    };
    auto *automatic = view->findChild<QToolButton *>("previewAuto");
    auto *cellView = view->findChild<QToolButton *>("previewCells");
    auto *gateView = view->findChild<QToolButton *>("previewGates");
    assert(automatic && cellView && gateView && automatic->isChecked());
    assert(view->previewMode() == PreviewMode::Auto);
    view->setCellGridVisible(false);
    zoom(.82);
    view->centerOn(5040, 4040);
    editor->scene->restoreClockRegions({{5040, 4040, 2}});
    editor->scene->setClockGridVisible(true);
    editor->findChild<QToolButton *>("tileMaj")->click();
    place(*editor, 4940, 4040);
    editor->findChild<QToolButton *>("tileFan3")->click();
    place(*editor, 5140, 4040);
    editor->selectModeButton->click();
    assert(view->tileOverviewVisible());
    const auto grab = [&](QPoint center) {
        QApplication::processEvents();
        const QPoint pos = view->mapFromScene(center);
        return view->viewport()->grab(QRect(pos - QPoint(33,33), QSize(66,66))).toImage();
    };
    const QPoint maj(4940,4040), fork(5140,4040);
    const auto first = grab(maj);
    assert(first != grab(fork)); // Identical pinless geometry, distinct declared logic.
    // Placement tools and preview level are independent.
    tabs->setCurrentIndex(0);
    QApplication::processEvents();
    assert(view->tileOverviewVisible() && grab(maj) == first);
    const QPoint freehand(5040, 4140), emptyClock(5040, 4040);
    editor->buttonGroup->button(int(Type::NormalCell))->click();
    place(*editor, freehand.x(), freehand.y());
    editor->selectModeButton->click();
    const auto before = cells(*editor);
    const auto declarations = editor->scene->declaredTiles;
    const auto transform = view->viewportTransform();
    assert(cellView->isVisible() && gateView->isVisible());
    cellView->click();
    assert(view->previewMode() == PreviewMode::Cells && !view->tileOverviewVisible());
    assert(grab(maj) != first && grab(maj) == grab(fork));
    view->setCellGridVisible(true);
    const auto sites = grab(maj), forkSites = grab(fork), loose = grab(freehand), clock = grab(emptyClock);
    gateView->click();
    assert(gateView->isChecked() && !cellView->isChecked() && !automatic->isChecked());
    assert(view->tileOverviewVisible() && grab(maj) == first);
    assert(grab(freehand) == loose && grab(emptyClock) == clock);
    assert(view->viewportTransform() == transform && tabs->currentIndex() == 0);

    // Hovering with a cell brush temporarily reveals only the target gate.
    editor->buttonGroup->button(int(Type::NormalCell))->click();
    const auto hover = [&](QPoint center) {
        QMouseEvent move(QEvent::MouseMove, view->mapFromScene(center), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &move);
    };
    hover(maj);
    assert(grab(maj) == sites);
    hover(fork);
    assert(grab(maj) == first);
    assert(grab(fork) == forkSites);
    editor->selectModeButton->click();
    view->setCellGridVisible(false);

    // A selected cell remains accessible even in a pinned gate view.
    for (auto *item : editor->scene->items(maj))
        if (item->type() == QCADCellItem::Type) item->setSelected(true);
    const auto selected = editor->scene->selectedItems();
    assert(selected.size() == 1);
    const auto editing = grab(maj);
    assert(editing != first);
    cellView->click();
    assert(grab(maj) == editing && editor->scene->selectedItems() == selected);
    editor->scene->clearSelection();

    wheel(240); // .82 * 1.25^2 is above the automatic gate range.
    assert(view->transform().m11() > 1.1 && !view->tileOverviewVisible());
    wheel(-240);
    assert(qFuzzyCompare(view->transform().m11(), .82) && !view->tileOverviewVisible());
    automatic->click();
    assert(view->tileOverviewVisible());
    wheel(240);
    assert(!view->tileOverviewVisible());
    wheel(-240);
    assert(view->tileOverviewVisible());
    gateView->click();
    tabs->setCurrentWidget(tiles);
    wheel(240);
    assert(view->tileOverviewVisible());
    zoom(.28);
    assert(view->tileOverviewVisible());
    zoom(.05);
    assert(!view->tileOverviewVisible() && view->previewMode() == PreviewMode::Gates);
    zoom(.28);
    assert(view->tileOverviewVisible());
    automatic->click();
    assert(!view->tileOverviewVisible());
    assert(before == cells(*editor) && declarations == editor->scene->declaredTiles);
    if (!file.isEmpty()) {
        editor->loadFile(file, false);
        assert(editor->scene->usesFastCells());
        tabs->setCurrentIndex(0);
        QApplication::processEvents();
        zoom(.75);
        view->centerOn(editor->scene->fastRenderBounds().center());
        QApplication::processEvents();
        assert(view->tileOverviewVisible());
        const auto out = qEnvironmentVariable("IFCN_QCA_OVERVIEW");
        const auto schematic = view->viewport()->grab();
        const bool modified = editor->isWindowModified();
        if (!out.isEmpty()) {
            assert(host.grab().save(out + "/qca-tiles.png"));
            assert(schematic.save(out + "/qca-canvas.png"));
        }
        cellView->defaultAction()->trigger();
        QApplication::processEvents();
        const auto physical = view->viewport()->grab();
        assert(editor->isWindowModified() == modified);
        assert(!view->tileOverviewVisible() && physical.toImage() != schematic.toImage());
        if (!out.isEmpty())
            assert(physical.save(out + "/qca-cells.png"));
    }
}

void checkMappedCrossings()
{
    // Snapshot the transient overlay during an actual viewport paint.
    struct Probe : QGraphicsRectItem {
        QCADScene::TileOverlay tiles;
        void paint(QPainter *, const QStyleOptionGraphicsItem *, QWidget *) override
        {
            const auto *canvas = static_cast<QCADScene *>(scene());
            if (canvas->tileOverlay) tiles = *canvas->tileOverlay;
        }
    };
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    auto *editor = host.findChild<MainWindow *>();
    editor->disableStartupRestore();
    host.resize(1520, 1050);
    host.show();
    editor->enterManualDesign();
    const auto layouts = QFileInfo(QString::fromUtf8(__FILE__)).absoluteDir().absoluteFilePath(
        "../results/Combinational/04-Fixed-2DDWave-Max-Compaction/");
    editor->loadFile(layouts + "TOY/1bitAdderMaj/Fixed-2DDWave-Max-Compaction__TOY__1bitAdderMaj.ifcn", false);
    auto *canvas = editor->scene;
    auto *view = editor->view;
    editor->selectModeButton->click();
    QApplication::processEvents();
    assert(canvas->usesFastCells());
    view->fitLayout(canvas->fastRenderBounds());
    const bool modified = editor->isWindowModified();
    Probe probe;
    probe.setRect(canvas->fastRenderBounds());
    canvas->addItem(&probe);
    const auto capture = [&] {
        probe.tiles.clear();
        view->viewport()->grab();
    };
    const auto logic = [&](int x, int y) {
        return probe.tiles.value({240 + 100 * x, 240 + 100 * y}).logic;
    };
    using namespace qca_tile;
    for (auto mode : {PreviewMode::Auto, PreviewMode::Gates}) {
        view->setPreviewMode(mode);
        capture();
        assert(probe.tiles.size() == 103);
        int crossings = 0;
        for (const auto &tile : qAsConst(probe.tiles)) {
            assert(!tile.logic.label.isEmpty());
            if (tile.logic.label == "CROSS") ++crossings;
        }
        // Fifteen zones carry two routes. Only thirteen have a bridge over
        // a main-layer wire. The crossings are on opposite ends of each pair.
        assert(crossings == 13);
        for (auto start : {QPoint(7, 2), QPoint(3, 6)}) {
            const auto left = logic(start.x(), start.y());
            const auto right = logic(start.x() + 1, start.y());
            assert(left.inputs == (West | North) && left.outputs == East);
            assert(right.inputs == West && right.outputs == (East | South));
            assert(left.parallel == East && right.parallel == West);
        }
        assert(logic(8, 2).label == "CROSS" && !logic(8, 2).trackSites);
        assert(logic(3, 6).label == "CROSS" && !logic(3, 6).trackSites);
        // Row-major 5x5 projections. The empty fourth row separates the
        // bend from the straight run in both tiles.
        assert(logic(7, 2).label == "PAIR" && logic(7, 2).trackSites == 0b11111'00000'11100'00100'00100u);
        assert(logic(4, 6).label == "PAIR" && logic(4, 6).trackSites == 0b00111'00000'11111'00000'00000u);
        // Different sources can cross a shared trunk. A common prefix by
        // itself must still be a wire, bend or real branch point.
        assert(logic(2, 2).label == "CROSS" && !logic(2, 2).parallel);
        assert(logic(7, 5).label == "WIRE" && logic(2, 1).label == "TURN");
        assert(logic(8, 5).label == "FANOUT" && logic(5, 1).label == "FANOUT");
    }
    canvas->setFastLayerVisible(2, false);
    capture();
    assert(logic(3, 6).label.isEmpty() && logic(8, 2).label.isEmpty());
    assert(logic(7, 2).label == "PAIR" && logic(4, 6).label == "PAIR");
    canvas->setFastLayerVisible(2, true);
    capture();
    assert(logic(3, 6).label == "CROSS");
    // A changed footprint invalidates its cached route, even when the view
    // does not move. Restoring the old cells must restore the gate as well.
    const auto savedCells = canvas->fastCellsByLayer();
    int wire = -1;
    for (int i = 0; i < savedCells.first().size(); ++i) {
        const auto &cell = savedCells.first().at(i);
        if (qAbs(cell.x - 940) < 50 && qAbs(cell.y - 740) < 50) {
            wire = i;
            break;
        }
    }
    assert(wire >= 0);
    canvas->removeFastCell(0, wire);
    capture();
    assert(logic(7, 5).label.isEmpty());
    assert(logic(3, 6).label == "CROSS");
    canvas->replaceFastCells(savedCells);
    capture();
    assert(logic(7, 5).label == "WIRE");
    view->setPreviewMode(PreviewMode::Cells);
    capture();
    assert(probe.tiles.isEmpty());
    assert(editor->isWindowModified() == modified);
    canvas->removeItem(&probe);

    // Four distinct ports, a vertical stack, and a double straight run
    // can all occur without an overpass.
    editor->loadFile(layouts + "IWLS93/cm42a/Fixed-2DDWave-Max-Compaction__IWLS93__cm42a.ifcn", false);
    view->setPreviewMode(PreviewMode::Gates);
    view->setCanvasScale(.72, view->viewport()->rect().center());
    view->centerOn(540, 840);
    probe.setRect(canvas->fastRenderBounds());
    canvas->addItem(&probe);
    capture();
    assert(logic(1, 5).label == "PAIR" && !logic(1, 5).parallel);
    assert(logic(1, 6).label == "PAIR" && logic(1, 6).trackSites);
    assert(logic(3, 6).label == "PAIR" && logic(3, 6).parallel == (West | East));
    canvas->removeItem(&probe);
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
        UiScale::settings().setValue("appearance/zoom", 115);
    }
    UiScale::initialize();
    checkSmallScaleRoutes();
    checkPhaseRendering();
    checkCanvas();
    const auto sample = QFileInfo(QString::fromUtf8(__FILE__)).absoluteDir().absoluteFilePath(
        "../results/Combinational/03-GA-2DDWave/TOY/FA/GA-2DDWave__TOY__FA.ifcn");
    checkOverview(qEnvironmentVariable("IFCN_QCA_SAMPLE", sample));
    checkMappedCrossings();
    checkTileEdits({}, work.filePath("manual-edit.qca"));
    checkTileEdits(sample, work.filePath("mapped-edit.qca"));
    checkTiles(false, work.filePath("manual.qca"));
    checkTiles(true, work.filePath("fast.qca"));
}
