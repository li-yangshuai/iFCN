#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/widgets/CircuitSchematicView.h"
#include "ui/widgets/LayeredStructure3DView.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QFileDialog>
#include <QGraphicsPathItem>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QSettings>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>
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

void checkWheelZoom()
{
    const auto uiZoom = UiScale::percent();
    const QPoint cursor(120, 85);
    const auto scroll = [&](QGraphicsView &view, int angle, int pixels = 0,
                            Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        auto *viewport = view.viewport();
        QWheelEvent wheel(cursor, viewport->mapToGlobal(cursor), QPoint(0, pixels), QPoint(0, angle),
                          Qt::NoButton, modifiers, pixels ? Qt::ScrollUpdate : Qt::NoScrollPhase, false);
        QApplication::sendEvent(viewport, &wheel);
        assert(wheel.isAccepted() && UiScale::percent() == uiZoom);
        return view.transform().m11();
    };
    QGraphicsScene scene(-10000, -10000, 20000, 20000);
    QCADView canvas;
    canvas.setScene(&scene);
    canvas.setEmptyStateVisible(false);
    canvas.resize(640, 480);
    canvas.show();
    QApplication::processEvents();
    const QPointF anchor = canvas.mapToScene(cursor);
    assert(qFuzzyCompare(scroll(canvas, 120), 1.25));
    assert((canvas.mapFromScene(anchor) - cursor).manhattanLength() <= 2);
    assert(qFuzzyCompare(scroll(canvas, -120, 0, Qt::ControlModifier), 1.0));
    assert(qFuzzyCompare(scroll(canvas, -120), 0.8));
    assert(qFuzzyCompare(scroll(canvas, 120), 1.0));
    assert((canvas.mapFromScene(anchor) - cursor).manhattanLength() <= 2);
    // A coarse angle accompanying a small touchpad movement must not jump a full notch.
    const auto small = scroll(canvas, 120, 2);
    assert(small > 1.0 && small < 1.01);
    assert(qFuzzyCompare(scroll(canvas, 0, -2), 1.0));
    assert(qFuzzyCompare(scroll(canvas, 1200), 1.25 * 1.25 * 1.25));
    canvas.setCanvasScale(47.0, cursor);
    assert(qFuzzyCompare(scroll(canvas, 120), 48.0));
    auto *cell = new QCADCellItem(CellType::NormalCell);
    scene.addItem(cell);
    assert(cell->cacheMode() == QGraphicsItem::DeviceCoordinateCache);
    canvas.setCanvasScale(0.055, cursor);
    assert(qFuzzyCompare(scroll(canvas, -120), 0.05));
    assert(cell->cacheMode() == QGraphicsItem::NoCache);
    auto *added = new QCADCellItem(CellType::NormalCell);
    scene.addItem(added);
    assert(added->cacheMode() == QGraphicsItem::NoCache);
    canvas.setCanvasScale(2.0, cursor);
    assert(cell->cacheMode() == QGraphicsItem::DeviceCoordinateCache &&
           added->cacheMode() == QGraphicsItem::DeviceCoordinateCache);

    QCADScene large;
    large.beginFastRenderBuild(1);
    large.addFastClock(240, 240, 0);
    large.addFastClock(32540, 28340, 1);
    large.finalizeFastRenderBuild();
    canvas.setScene(&large);
    canvas.fitLayout(large.fastRenderBounds());
    const auto fit = canvas.transform().m11();
    assert(fit < 0.05);
    const auto zoomedOut = scroll(canvas, -120);
    assert(zoomedOut < fit);
    canvas.setCanvasScale(0.25, cursor);
    for (int i = 0; i < 16; ++i) scroll(canvas, -120);
    assert(canvas.transform().m11() < fit);
    canvas.setCanvasScale(0, cursor);
    assert(canvas.transform().m11() > 0.0 && canvas.transform().m11() < 0.01);
    assert(scroll(canvas, 120) > canvas.minimumCanvasScale());
    canvas.setScene(&scene);

    CircuitSchematicView schematic;
    LayeredStructure3DView structure;
    for (QGraphicsView *view : QList<QGraphicsView *>{&schematic, &structure}) {
        view->scene()->setSceneRect(0, 0, 1000, 800);
        view->resize(420, 320);
        view->show();
        QApplication::processEvents();
        const auto fit = view->transform().m11();
        assert(qFuzzyCompare(scroll(*view, 120), fit * 1.25));
        assert(qFuzzyCompare(scroll(*view, -120), fit));
    }
}

void checkLargeSchematic()
{
    CircuitSchematicView view;
    QVector<CircuitSchematicView::ClockRecord> clocks;
    QVector<QPoint> horizontal, vertical;
    for (int x = 0; x < 324; ++x) {
        horizontal.append(QPoint(x, 140));
        for (int y = 0; y < 282; ++y) clocks.append({{x, y}, (x + y) % 4});
    }
    for (int y = 0; y < 282; ++y) vertical.append(QPoint(160, y));
    view.setCircuit("cross", {{0, "a", "input", horizontal.first()}, {1, "y", "output", horizontal.last()},
                              {2, "b", "input", vertical.first()}, {3, "z", "output", vertical.last()}},
                    {{0, 1, horizontal}, {2, 3, vertical}}, clocks);
    // Neither clock rectangles nor their labels should become individual scene items.
    const auto items = view.scene()->items();
    assert(items.size() < 20);
    int wires = 0;
    for (auto *item : items) {
        auto *wire = qgraphicsitem_cast<QGraphicsPathItem *>(item);
        if (!wire || !wire->flags().testFlag(QGraphicsItem::ItemIsSelectable)) continue;
        assert(wire->path().elementCount() == 2);
        assert(wire->shape().contains(wire->path().pointAtPercent(0.5)));
        ++wires;
    }
    assert(wires == 2);
    view.selectNode(3);
    assert(view.scene()->selectedItems().size() == 1);
    view.clearSelectionState();
    QImage image(320, 240, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    view.scene()->render(&painter);
    painter.end();
    int visiblePixels = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qGray(image.pixel(x, y)) < 220) ++visiblePixels;
    assert(visiblePixels > 200);

    // Sparse clock grids retain the first explicit phase and mark missing cells.
    view.setCircuit("sparse", {{0, "a", "input", {-1, 0}}, {1, "y", "output", {1, 0}}},
                    {{0, 1, {{-1, 0}, {0, 0}, {1, 0}}}}, {{{-1, 0}, 3}, {{-1, 0}, 2}});
    QTemporaryDir output;
    QFile svg(output.filePath("sparse.svg"));
    assert(output.isValid() && view.exportToSvg(svg.fileName()) && svg.open(QIODevice::ReadOnly));
    const auto data = svg.readAll();
    assert(data.contains("P3") && data.contains("P-") && !data.contains("P2"));
    assert(view.exportToPdf(output.filePath("sparse.pdf")));
}

void checkLargeStructure()
{
    LayeredStructure3DView view;
    view.resize(400, 300);
    view.show();
    QApplication::processEvents();
    QVector<LayeredStructure3DView::ClockRegionRecord> clocks;
    QVector<QVector<LayeredStructure3DView::CellRecord>> layers(3);
    for (int y = 0; y < 60; ++y) {
        for (int x = 0; x < 200; ++x) {
            const int layer = x % 3;
            layers[layer].append({x * GRID_SIZE, y * GRID_SIZE, layer, 0, CellType::NormalCell, {}});
            if (x % 5 == 2 && y % 5 == 2) clocks.append({x * GRID_SIZE, y * GRID_SIZE, 0});
        }
    }
    view.setStructure(4, clocks, layers, {});
    assert(view.scene()->items().size() < 100);
    const auto fit = view.transform().m11();
    assert(fit > 0 && view.viewport()->rect().contains(view.mapFromScene(view.sceneRect()).boundingRect()));

    // Check cell hues independently of antialiasing and the neutral clock plates.
    const auto checkCells = [&](int phase) {
        const auto image = view.viewport()->grab().toImage();
        int green = 0, magenta = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const auto pixel = image.pixel(x, y);
                if (qGreen(pixel) > qMax(qRed(pixel), qBlue(pixel)) + 20) ++green;
                if (qGreen(pixel) + 20 < qMin(qRed(pixel), qBlue(pixel))) ++magenta;
            }
        }
        assert(phase == 0 ? green > 100 && magenta < green : magenta > 100 && green < magenta);
    };
    checkCells(0);
    // The same bounds and cell count must not reuse the previous overview.
    for (auto &layer : layers)
        for (auto &cell : layer) cell.phase = 1;
    view.setStructure(4, clocks, layers, {});
    checkCells(1);
    for (int i = 0; i < 15; ++i) view.zoomIn();
    view.centerOn(view.sceneRect().center());
    const auto zoom = view.transform().m11();
    assert(zoom > 1);
    view.setStructure(4, clocks, layers, {});
    assert(qFuzzyCompare(view.transform().m11(), zoom));
    checkCells(1);
    view.fitToStructure();
    assert(qFuzzyCompare(view.transform().m11(), fit));

    view.setStructure(4, {{40, 40, 0}}, {{{40, 40, 0, 1, CellType::NormalCell, {}}}},
                      {{0, 0, 0, 0, 4, "1B1B1B1B", {}}});
    QTemporaryDir output;
    QFile svg(output.filePath("structure.svg"));
    assert(output.isValid() && view.exportToSvg(svg.fileName()) && svg.open(QIODevice::ReadOnly));
    const auto data = svg.readAll();
    assert(data.contains("0x1B1B1B1B") && !data.contains("<image"));
    assert(data.contains("<path") || data.contains("<polygon"));
}

void placeNormalCell(QCADScene *scene, int x, int y, QEvent::Type type = QEvent::GraphicsSceneMousePress)
{
    scene->setItemType(CellType::NormalCell);
    QGraphicsSceneMouseEvent event(type);
    event.setScenePos(QPointF(x, y));
    event.setButton(Qt::LeftButton);
    event.setButtons(Qt::LeftButton);
    QApplication::sendEvent(scene, &event);
}

void insert(MainWindow *editor, int x, int y)
{
    editor->insertModeButton->click();
    placeNormalCell(editor->scene, x, y);
    editor->selectModeButton->click();
    editor->view->setFocus();
    QApplication::processEvents();
}

void checkImmediatePlacement()
{
    assert(QCADScene::snapToGrid({30, -30}) == QPointF(20, -20));
    assert(QCADScene::snapToGrid({30.1, -30.1}) == QPointF(40, -40));
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1360, 830);
    editor.show();
    QApplication::processEvents();
    editor.buttonGroup->button(int(CellType::NormalCell))->click();
    auto *view = editor.view;
    auto *viewport = view->viewport();
    view->resetTransform();
    view->scale(2.4, 2.4);
    view->centerOn(5000, 4000);
    QApplication::processEvents();

    struct PaintWatch : QObject {
        QPoint target;
        bool painted = false;
        bool eventFilter(QObject *, QEvent *event) override
        {
            if (event->type() == QEvent::Paint && static_cast<QPaintEvent *>(event)->region().contains(target))
                painted = true;
            return false;
        }
    } watch;
    viewport->installEventFilter(&watch);
    // Send actual viewport events back-to-back. Each site must be painted
    // before release, without pumping queued events between clicks.
    for (int i = 0; i < 10; ++i) {
        const QPointF site(4920 + i * GRID_SIZE, 4000);
        watch.target = view->mapFromScene(site);
        watch.painted = false;
        assert(viewport->rect().contains(watch.target));
        // Just one screen pixel past the midpoint is less than one scene unit.
        const auto point = i == 0 ? watch.target : watch.target - QPoint(23, 0);
        QMouseEvent down(i == 4 ? QEvent::MouseButtonDblClick : QEvent::MouseButtonPress,
                         point, viewport->mapToGlobal(point), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &down);
        assert(editor.layers.at(0).size() == i + 1);
        assert(editor.layers.at(0).last()->pos() == site);
        assert(watch.painted);
        QMouseEvent up(QEvent::MouseButtonRelease, point, viewport->mapToGlobal(point),
                       Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(viewport, &up);
    }
    click(&editor, "editUndo");
    assert(editor.layers.at(0).size() == 9 && editor.layers.at(0).last()->pos() == QPointF(5080, 4000));
    click(&editor, "editRedo");
    assert(editor.layers.at(0).size() == 10 && editor.layers.at(0).last()->pos() == QPointF(5100, 4000));
}

void checkContinuousInsert()
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1360, 830);
    editor.show();
    QApplication::processEvents();
    for (auto *button : editor.clockSchemeGroup->buttons())
        if (button->text() == "2DDWave") button->click();
    const auto zones = editor.scene->clockRegions();
    assert(!zones.isEmpty() && !editor.scene->usesFastCells());
    insert(&editor, 5000, 4000);
    action(&editor, "addCellLayer")->trigger();
    assert(editor.layerComboBox->currentIndex() == 1);
    editor.insertModeButton->click();
    placeNormalCell(editor.scene, 5000, 4000);
    QApplication::processEvents();

    auto *table = editor.layoutInfoTable;
    const auto checkCount = [table](int expected) {
        int row = 0;
        while (row < table->rowCount() && table->item(row, 0)->text() != "Cell count") ++row;
        assert(row < table->rowCount());
        const auto *value = table->item(row, 1);
        assert(value->text() == QString::number(expected));
        assert(value->toolTip() == QStringLiteral("<qt>%1</qt>").arg(expected));
    };
    // Consecutive presses must update the count synchronously without resetting the table.
    int resets = 0;
    const auto watch = QObject::connect(table->model(), &QAbstractItemModel::modelReset, [&] { ++resets; });
    for (int i = 1; i < 12; ++i) {
        // At low zoom Qt may deliver a double-click even across adjacent cells.
        placeNormalCell(editor.scene, 5000 + i * 20, 4000,
                        i == 5 ? QEvent::GraphicsSceneMouseDoubleClick : QEvent::GraphicsSceneMousePress);
        checkCount(i + 2);
    }
    placeNormalCell(editor.scene, 5220, 4000, QEvent::GraphicsSceneMouseDoubleClick);
    checkCount(13);
    QApplication::processEvents();
    QObject::disconnect(watch);
    assert(resets == 0);

    const auto checkLayout = [&](int upperCount, int lastX) {
        assert(editor.layers.size() == 2 && editor.layers[0].size() == 1);
        assert(editor.layers[0].first()->pos() == QPointF(5000, 4000));
        assert(editor.layers[1].size() == upperCount);
        const auto *cell = qgraphicsitem_cast<QCADCellItem *>(editor.layers[1].last());
        assert(cell && cell->pos() == QPointF(lastX, 4000) && simon::timezone(*cell) == (lastX / 100 + 40) % 4);
        checkCount(upperCount + 1);
        const auto restored = editor.scene->clockRegions();
        assert(restored.size() == zones.size());
        for (int i = 0; i < zones.size(); ++i)
            assert(restored[i].x == zones[i].x && restored[i].y == zones[i].y && restored[i].phase == zones[i].phase);
    };
    checkLayout(12, 5220);
    auto *first = editor.layers.at(1).first();
    first->setData(0x7001, true);
    click(&editor, "editUndo");
    checkLayout(11, 5200);
    assert(editor.layers.at(1).first()->data(0x7001).toBool());
    click(&editor, "editRedo");
    checkLayout(12, 5220);
    assert(editor.layers.at(1).first()->data(0x7001).toBool());
    click(&editor, "editUndo");
    assert(action(&editor, "editRedo")->isEnabled());
    insert(&editor, 5340, 4000);
    checkLayout(12, 5340);
    assert(!action(&editor, "editRedo")->isEnabled());
    editor.layerComboBox->GetItem(1)->setCheckState(Qt::Unchecked);
    click(&editor, "editUndo");
    insert(&editor, 5000, 4000);
    checkLayout(11, 5200);
    assert(action(&editor, "editRedo")->isEnabled());
}

void checkPhaseSelection(MainWindow *editor)
{
    auto *combo = editor->clockComboBox;
    combo->setCurrentIndex(2);
    insert(editor, 100, 100);
    combo->setCurrentIndex(1);
    const auto cell = [editor] {
        return qgraphicsitem_cast<QCADCellItem *>(editor->layers.at(0).first());
    };
    assert(simon::timezone(*cell()) == 2);
    cell()->setSelected(true);

    // Selecting the displayed row emits activated but no currentIndexChanged.
    combo->showPopup();
    QApplication::processEvents();
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(combo->view(), &enter);
    QApplication::processEvents();
    assert(simon::timezone(*cell()) == 1);
    // Changing the row emits both signals but must remain one undo step.
    shortcut(combo, Qt::Key_Down, Qt::NoModifier);
    assert(simon::timezone(*cell()) == 2);
    click(editor, "editUndo");
    assert(simon::timezone(*cell()) == 1);
    click(editor, "editUndo");
    assert(simon::timezone(*cell()) == 2);
    click(editor, "editUndo");
    assert(editor->layers.at(0).isEmpty());
}

void checkWorkspaceScreenshot(MainWindow *editor, const QTemporaryDir &dir)
{
    const auto save = [&](const QString &name) {
        QTimer::singleShot(0, [path = dir.filePath(name)] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            assert(dialog);
            dialog->selectFile(path);
            QMetaObject::invokeMethod(dialog, "accept");
        });
        action(editor, "saveWorkspaceScreenshot")->trigger();
    };
    save("workspace.pdf");
    QFile pdf(dir.filePath("workspace.pdf"));
    assert(pdf.open(QIODevice::ReadOnly));
    const auto data = pdf.readAll();
    assert(data.startsWith("%PDF-") && data.trimmed().endsWith("%%EOF"));
    save("workspace");
    assert(!QImage(dir.filePath("workspace.png")).isNull());
    save("workspace.unknown");
    assert(!QFileInfo::exists(dir.filePath("workspace.unknown")));
    auto *summary = editor->customStatusBar->findChild<QLabel *>("latestStatusMessage");
    assert(summary && summary->toolTip().contains("Could not save the image"));
}

void checkPlacementLog()
{
    CustomStatusBar status;
    auto *summary = status.findChild<QLabel *>("latestStatusMessage");
    auto *show = status.findChild<QToolButton *>("statusDetailsButton");
    auto *log = status.findChild<QScrollArea *>("statusLog")->widget()->layout();
    assert(summary && show && !show->isChecked());
    for (int i = 0; i < 105; ++i)
        status.addPlacementMessage("Placed cell " + QString::number(i));
    assert(summary->toolTip() == "Placed cell 104" && log->count() == 0);
    show->click();
    const auto row = [log](int i) { return qobject_cast<QLabel *>(log->itemAt(i)->widget()); };
    assert(log->count() == 100 && row(0)->text().endsWith("Placed cell 5"));
    assert(row(99)->text().endsWith("Placed cell 104"));
    status.addMessage("Open " + QCoreApplication::applicationFilePath());
    assert(log->count() == 100 && row(99)->text().contains("href="));
    status.addPlacementMessage("Placed cell 105");
    assert(row(99)->textFormat() == Qt::PlainText && row(99)->text().endsWith("Placed cell 105"));
}

int fastCount(const MainWindow *editor)
{
    int count = 0;
    for (const auto &layer : editor->scene->fastCellsByLayer()) count += layer.size();
    return count;
}

void checkCustomCellPaste(TabbedMainWindow &host, MainWindow *source, MainWindow *mapped, const QString &file)
{
    // Imported dots use absolute file coordinates. Pasting translates the
    // center by a grid pitch and leaves every local offset unchanged.
    simon::QCACell model;
    model.name = "probeCustom";
    model.function = simon::FCNCellFunction::INPUT;
    model.x = 3200.125;
    model.y = 2800.375;
    model.width = 17.625;
    model.height = 17.875;
    model.dot_diameter = 4.25;
    model.dots = {{{3204.875, 2796.25, 4.625, 1.25e-20, 0.125, -0.03125},
                   {3204.5, 2805}, {3195.5, 2805}, {3195.5, 2796}}};
    const auto check = [&](QGraphicsItem *item, int shift, int phase) {
        const auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        assert(cell && cell->name == model.name && cell->function == model.function);
        assert(cell->pos() == QPointF(model.x + shift, model.y + shift) && simon::timezone(*cell) == phase);
        assert(cell->width == model.width && cell->height == model.height && cell->dot_diameter == model.dot_diameter);
        for (size_t i = 0; i < model.dots.size(); ++i) {
            const auto &original = model.dots[i], &dot = cell->dots[i];
            assert(dot.x == original.x - model.x && dot.y == original.y - model.y);
            assert(dot.diameter == original.diameter && dot.charge == original.charge);
            assert(dot.spin == original.spin && dot.potential == original.potential);
        }
    };
    const auto selected = [](MainWindow *editor) {
        const auto items = editor->scene->selectedItems();
        assert(items.size() == 1);
        return items.first();
    };
    auto *input = new QCADCellItem(model);
    source->scene->cellItemInserted(input);
    input->setSelected(true);
    click(source, "editCopy");
    auto *pages = qobject_cast<QStackedWidget *>(host.centralWidget());
    assert(pages && mapped->scene->usesFastCells());
    pages->setCurrentWidget(mapped);
    click(mapped, "editPaste");
    check(selected(mapped), GRID_SIZE, 0);
    const int phase = mapped->clockComboBox->currentIndex() == 2 ? 3 : 2;
    mapped->clockComboBox->setCurrentIndex(phase);
    click(mapped, "editUndo");
    click(mapped, "editRedo");
    mapped->scene->selectFastCells(0, mapped->scene->fastCellsByLayer().first().size() - 1);
    check(selected(mapped), GRID_SIZE, phase);
    click(mapped, "editCopy");
    const auto checkDrawing = [&] {
        QFile svg(file + ".svg");
        assert(mapped->exportCellLevelLayout(svg.fileName()) && svg.open(QIODevice::ReadOnly));
        const auto xml = svg.readAll();
        assert(xml.contains("width=\"17.625\"") && xml.contains("height=\"17.875\""));
        assert(xml.contains("r=\"2.3125\""));
    };
    checkDrawing();
    // The mapped layer must also serialize correctly without graphics items.
    mapped->scene->setEditMode(EditMode::DragScene);
    checkDrawing();
    bool saved = false;
    assert(QMetaObject::invokeMethod(mapped, "slotSave", Q_RETURN_ARG(bool, saved)));
    assert(saved && !mapped->isWindowModified());
    auto *reopened = host.openFileInNewTab(file);
    assert(reopened && !reopened->scene->usesFastCells());
    check(reopened->layers.first().last(), GRID_SIZE, phase);
    click(reopened, "editPaste");
    check(selected(reopened), 2 * GRID_SIZE, phase);

    // Two distinct centers that round to the same mapped site must not
    // result in a partial paste.
    pages->setCurrentWidget(source);
    auto neighbor = model;
    neighbor.x += 0.125;
    auto *second = new QCADCellItem(neighbor);
    source->scene->cellItemInserted(second);
    input->setSelected(true);
    second->setSelected(true);
    click(source, "editCopy");
    pages->setCurrentWidget(mapped);
    mapped->scene->setEditMode(EditMode::Select);
    const int before = fastCount(mapped);
    click(mapped, "editPaste");
    assert(fastCount(mapped) == before && !mapped->isWindowModified());
}

void checkFastInsertLimit()
{
    const auto previous = qgetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", "2");
    QCADScene scene;
    scene.beginFastRenderBuild(1);
    scene.addFastCell(0, 0, 0, 0, CellType::NormalCell);
    scene.finalizeFastRenderBuild();
    scene.setEditMode(EditMode::Insert);
    const auto put = [&](int x, bool expected = true) {
        const bool inserted = scene.insertFastCell(new QCADCellItem(x, 0, 0, 2, CellType::InputCell, "InputSignal"), 0);
        assert(inserted == expected);
    };
    scene.setFastLayerVisible(0, false);
    put(20, false);
    assert(!scene.isFastCellOccupied(0, 20, 0));
    scene.setFastLayerVisible(0, true);
    put(20);
    put(20, false);
    scene.selectFastCells(0, 1);
    assert(scene.selectedItems().size() == 1);
    auto *cell = qgraphicsitem_cast<QCADCellItem *>(scene.selectedItems().first());
    assert(cell && cell->pos() == QPointF(20, 0) && cell->data(QCADScene::FastIndexRole).toInt() == 1);
    // Crossing back under the proxy limit must also repaint the distant
    // site that was drawn by the tiled renderer, outside the restored items.
    scene.setSceneRect(-50, -50, 1000, 100);
    const auto before = scene.fastCellsByLayer().first();
    const bool tiled = scene.insertFastCell(new QCADCellItem(800, 0), 0);
    assert(tiled && scene.items().isEmpty());
    QApplication::processEvents();
    bool erased = false;
    const auto watch = QObject::connect(&scene, &QGraphicsScene::changed, [&](const QList<QRectF> &areas) {
        for (const auto &area : areas) erased |= area.contains(QPointF(800, 0));
    });
    const bool undone = scene.undoFastInsertion(0, before);
    QApplication::processEvents();
    QObject::disconnect(watch);
    assert(undone && erased && !scene.isFastCellOccupied(0, 800, 0) && scene.itemAt(0, 0, QTransform()));
    // The third cell retires all proxies. Subsequent inserts still update the spatial index.
    put(40);
    assert(scene.items().isEmpty());
    put(60);
    put(60, false);
    assert(scene.items().isEmpty());
    const auto &cells = scene.fastCellsByLayer().first();
    assert(cells.size() == 4 && cells.last().phase == 2 && cells.last().name == "InputSignal");
    assert(scene.isFastCellOccupied(0, 60, 0) && scene.fastRenderBounds().contains(QPointF(60, 0)));
    if (previous.isNull()) qunsetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    else qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", previous);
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
    checkWheelZoom();
    checkLargeSchematic();
    checkLargeStructure();
    checkImmediatePlacement();
    checkPlacementLog();
    checkFastInsertLimit();
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    auto *editor = host.findChild<MainWindow *>();
    editor->disableStartupRestore();
    host.resize(1360, 830);
    host.show();
    host.activateWindow();
    editor->view->setFocus();
    app.processEvents();
    for (const char *name : {"editCopy", "editCut", "editPaste", "editDelete", "editUndo", "editRedo"})
        assert(!action(editor, name)->isEnabled());

    // Undo must restore an input label displaced by a neighbouring wire.
    editor->insertModeButton->click();
    editor->scene->setItemType(CellType::InputCell);
    QGraphicsSceneMouseEvent press(QEvent::GraphicsSceneMousePress);
    press.setScenePos(QPointF(5000, 4000));
    press.setButton(Qt::LeftButton);
    press.setButtons(Qt::LeftButton);
    QApplication::sendEvent(editor->scene, &press);
    const auto labelPosition = [&] {
        auto *input = qgraphicsitem_cast<QCADCellItem *>(editor->layers.at(0).first());
        assert(input && input->nameLabel);
        return input->nameLabel->pos();
    };
    const auto initial = labelPosition();
    placeNormalCell(editor->scene, 5020, 4000);
    assert(labelPosition() != initial);
    click(editor, "editUndo");
    assert(labelPosition() == initial);
    click(editor, "editUndo");

    insert(editor, 100, 100);
    insert(editor, 120, 100);
    insert(editor, 140, 120); // Obstruct only the second cell's first paste destination.
    // Ctrl+Z during a drag must discard the uncommitted graphics position.
    auto *moving = editor->layers.at(0).first();
    moving->setSelected(true);
    moving->grabMouse();
    moving->setPos(180, 100);
    assert(editor->scene->mouseGrabberItem() == moving);
    shortcut(editor->view, Qt::Key_Z);
    assert(!editor->scene->mouseGrabberItem() && editor->layers.at(0).size() == 2);
    const auto *restored = qgraphicsitem_cast<QCADCellItem *>(editor->layers.at(0).first());
    assert(restored && restored->pos() == QPointF(100, 100) && simon::x(*restored) == 100);
    click(editor, "editRedo");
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
    if (editor->verilogSourceDock->isHidden()) action(editor, "panel_source")->trigger();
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
    // A single placement must preserve existing editable cells and the clock overlay.
    constexpr int marker = 0x7001;
    int marked = 0;
    for (auto *item : mapped->scene->items()) {
        if (!item->data(QCADScene::FastIndexRole).isValid()) continue;
        item->setData(marker, true);
        ++marked;
    }
    assert(marked > 0);
    int clockChanges = 0;
    const auto watch = QObject::connect(mapped->scene, &QCADScene::clockRegionsChanged,
                                        [&] { ++clockChanges; });
    insert(mapped, 5000, 4000);
    insert(mapped, 5000, 4000);
    click(mapped, "editUndo");
    assert(fastCount(mapped) == original + 2 && !mapped->scene->isFastCellOccupied(0, 5000, 4000));
    click(mapped, "editRedo");
    assert(fastCount(mapped) == original + 3 && mapped->scene->isFastCellOccupied(0, 5000, 4000));
    QObject::disconnect(watch);
    assert(clockChanges == 0);
    for (auto *item : mapped->scene->items())
        if (item->data(marker).toBool()) --marked;
    assert(marked == 0);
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
    checkCustomCellPaste(host, loaded, mapped, file);
    checkContinuousInsert();
    MainWindow workspaceEditor;
    workspaceEditor.disableStartupRestore();
    workspaceEditor.resize(1360, 830);
    workspaceEditor.show();
    workspaceEditor.activateWindow();
    app.processEvents();
    checkPhaseSelection(&workspaceEditor);
    checkWorkspaceScreenshot(&workspaceEditor, dir);
}
