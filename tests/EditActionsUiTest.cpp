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
#include <QInputDialog>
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
#include <limits>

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
    const auto check = [&](QGraphicsItem *item, int shift, int phase, const std::string &suffix = {}) {
        const auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        assert(cell && cell->name == model.name + suffix && cell->function == model.function);
        assert(cell->IOName == QString::fromStdString(cell->name));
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
    // Repeated pastes reserve distinct input names without renaming the
    // clipboard or changing the imported model's geometry.
    click(mapped, "editPaste");
    check(selected(mapped), 2 * GRID_SIZE, phase, "_1");
    click(mapped, "editPaste");
    check(selected(mapped), 3 * GRID_SIZE, phase, "_2");
    click(mapped, "editUndo");
    click(mapped, "editUndo");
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
    check(selected(reopened), 2 * GRID_SIZE, phase, "_1");
    assert(QMetaObject::invokeMethod(reopened, "slotSave", Q_RETURN_ARG(bool, saved)) && saved);
    auto *copy = host.openFileInNewTab(file);
    assert(copy);
    check(copy->layers.first().last(), 2 * GRID_SIZE, phase, "_1");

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

void checkStandaloneOpen(const QString &path)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.show();
    auto *scene = editor.scene;
    scene->beginFastRenderBuild(1);
    scene->addFastCell(100, 100, 0, 0, CellType::NormalCell);
    scene->addFastCell(120, 100, 0, 0, CellType::NormalCell);
    scene->finalizeFastRenderBuild();
    editor.pushUndoSnapshot();
    scene->selectFastCells(0, 1);
    action(&editor, "editDelete")->trigger();
    assert(editor.isWindowModified() && editor.layers.first().isEmpty() && fastCount(&editor) == 1);
    editor.view->recentRequested(path);
    assert(editor.isWindowModified() && fastCount(&editor) == 1 && editor.currentFilePath().isEmpty());
    MainWindow *opened = nullptr;
    for (auto *widget : QApplication::topLevelWidgets()) {
        auto *other = qobject_cast<MainWindow *>(widget);
        if (other && other != &editor && other->currentFilePath() == path) opened = other;
    }
    assert(opened && opened->isVisible());
    opened->close();
    action(&editor, "editUndo")->trigger();
    assert(fastCount(&editor) == 2);
}

void checkCrossingPaintOrder(bool tiled)
{
    const auto previous = qgetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", tiled ? "1" : "100");
    QCADScene scene;
    scene.beginFastRenderBuild(3);
    scene.addFastClock(40, 40, 0);
    scene.addFastCell(20, 40, 0, 1, CellType::NormalCell);
    scene.addFastCell(40, 40, 0, 1, CellType::NormalCell);
    scene.addFastCell(40, 40, 2, 1, CellType::CrossoverCell);
    scene.addFastCell(60, 40, 2, 1, CellType::CrossoverCell);
    scene.finalizeFastRenderBuild();
    const auto paint = [&](bool exporting = true) {
        QImage image(320, 120, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF source(8, 28, 64, 24);
        if (exporting) scene.renderForExport(&painter, image.rect(), source);
        else scene.render(&painter, image.rect(), source);
        painter.end();
        return image;
    };
    // Three neighboring sites: lower wire, crossing, upper wire. Both the
    // crossing and the isolated wire below the active layer must be retained.
    const auto base = paint();
    assert(base.pixelColor(160, 60).lightness() < 50);
    assert(base.pixelColor(60, 60).lightness() > 50);
    assert(paint(false).pixelColor(160, 60).lightness() < 50);
    scene.setCurrentLayerIndex(2);
    assert(paint(false).pixelColor(160, 60).lightness() < 50);
    assert(paint() == base);
    scene.selectFastCells(2, 0);
    assert(scene.selectedItems().size() == 2);
    assert(paint() == base && scene.selectedItems().size() == 2);
    scene.setFastLayerVisible(2, false);
    const auto lower = paint();
    assert(lower.pixelColor(160, 60) == base.pixelColor(60, 60));
    scene.setFastLayerVisible(2, true);
    assert(paint() == base);
    if (previous.isNull()) qunsetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    else qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", previous);
}

void checkPortInsertion(bool fast)
{
    QCADScene scene;
    if (fast) {
        scene.beginFastRenderBuild(2);
        scene.addFastCell(40, 40, 1, 0, CellType::OutputCell, "in0");
        scene.finalizeFastRenderBuild();
        scene.setFastLayerVisible(1, false);
    } else {
        auto *hidden = new QCADCellItem(40, 40, 1, 0, CellType::OutputCell, "in0");
        scene.addItem(hidden);
        hidden->setVisible(false);
    }
    QStringList names;
    QObject::connect(&scene, &QCADScene::cellItemInserted, [&](QCADCellItem *cell) {
        names << cell->IOName;
        if (fast) {
            assert(scene.insertFastCell(cell, 0));
        } else {
            scene.addItem(cell);
        }
    });
    scene.setEditMode(EditMode::Insert);
    for (const auto type : {CellType::InputCell, CellType::OutputCell, CellType::InputCell, CellType::OutputCell}) {
        scene.setItemType(type);
        QGraphicsSceneMouseEvent event(QEvent::GraphicsSceneMousePress);
        event.setScenePos({100.0 + names.size() * 100, 100});
        event.setButton(Qt::LeftButton);
        event.setButtons(Qt::LeftButton);
        QApplication::sendEvent(&scene, &event);
    }
    assert(names == QStringList({"in1", "out0", "in2", "out1"}));
}

void checkPortsAndGraphics(const QString &path)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1200, 760);
    editor.show();
    editor.enterManualDesign();
    assert(QMetaObject::invokeMethod(&editor, "slotAddLayer"));
    editor.layerComboBox->setCurrentIndex(0);
    auto *scene = editor.scene;
    scene->beginFastRenderBuild(2);
    scene->addFastCell(100, 100, 0, 0, CellType::FixedCell_0);
    scene->addFastCell(200, 100, 0, 1, CellType::FixedCell_1);
    scene->addFastCell(300, 100, 0, 2, CellType::OutputCell, "probe");
    scene->addFastCell(400, 100, 0, 3, CellType::InputCell, "probe_2");
    scene->addFastCell(500, 100, 1, 0, CellType::OutputCell, "probe_1");
    scene->finalizeFastRenderBuild();
    editor.refreshInputNames();
    editor.pushUndoSnapshot();
    editor.selectModeButton->click();
    editor.view->setFocus();
    QApplication::processEvents();

    auto *output = qgraphicsitem_cast<QCADCellItem *>(scene->itemAt(300, 100, QTransform()));
    assert(output);
    for (const QString name : {"   ", "probe_1", "  probe_2 "}) {
        QTimer::singleShot(0, [name] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            assert(dialog);
            dialog->setTextValue(name);
            dialog->accept();
        });
        QGraphicsSceneMouseEvent rename(QEvent::GraphicsSceneMouseDoubleClick);
        rename.setButton(Qt::LeftButton);
        rename.setScenePos(output->pos());
        scene->sendEvent(output, &rename);
        assert(output->IOName == "probe" && scene->fastCellsByLayer().first().at(2).name == "probe");
    }

    // Changing the active layer must not drop fixed polarization labels.
    // Selection is visible on the canvas and must survive a clean export.
    const auto checkSvg = [&] {
        QFile svg(path + ".svg");
        assert(editor.exportCellLevelLayout(svg.fileName()) && svg.open(QIODevice::ReadOnly));
        const auto xml = svg.readAll();
        assert(!xml.contains("#ff0000"));
        assert(xml.contains(">-1.00</text>") && xml.contains(">1.00</text>"));
    };
    const auto render = [&] {
        QImage image(1200, 80, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        scene->renderForExport(&painter, image.rect(), scene->exportContentBounds());
        painter.end();
        return image;
    };
    scene->selectFastCells(0, 0);
    checkSvg();
    const auto selected = render();
    assert(scene->selectedItems().size() == 4);
    editor.layerComboBox->setCurrentIndex(1);
    checkSvg();
    assert(render() == selected);
    editor.layerComboBox->setCurrentIndex(0);

    // The hidden layer reserves probe_1 and the clipboard reserves probe_2.
    editor.layerComboBox->GetItem(1)->setCheckState(Qt::Unchecked);
    assert(QMetaObject::invokeMethod(editor.layerComboBox, "slotVisible", Q_ARG(int, 1)));
    scene->selectFastCells(0, 2);
    click(&editor, "editCopy");
    click(&editor, "editPaste");
    const auto checkPorts = [&] {
        const auto &cells = scene->fastCellsByLayer().first();
        assert(cells.size() == 6 && cells.at(4).name == "probe_3" && cells.at(5).name == "probe_2_1");
    };
    checkPorts();
    click(&editor, "editUndo");
    assert(scene->fastCellsByLayer().first().size() == 4);
    click(&editor, "editRedo");
    checkPorts();
    QTimer::singleShot(0, [path] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        dialog->selectFile(path);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    bool saved = false;
    assert(QMetaObject::invokeMethod(&editor, "slotSaveAs", Q_RETURN_ARG(bool, saved)) && saved);
    assert(editor.loadFile(path, false) && !scene->usesFastCells());
    checkSvg();
    auto *pasted = qgraphicsitem_cast<QCADCellItem *>(editor.layers.first().at(4));
    assert(pasted && pasted->IOName == "probe_3");
    pasted->setSelected(true);
    click(&editor, "editCopy");
    click(&editor, "editPaste");
    const auto *again = qgraphicsitem_cast<QCADCellItem *>(editor.layers.first().last());
    assert(again && again->IOName == "probe_3_1");
}

void checkPhasePaste(bool fast)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1200, 760);
    editor.show();
    editor.enterManualDesign();
    auto *scene = editor.scene;
    const QVector<QCADScene::ClockRegionRecord> zones{{40, 40, 3}, {140, 40, 1}, {40, 140, 3}, {140, 240, 1}};
    // Same-phase source, manual override, missing destination, missing source.
    const int y[] = {0, 20, 100, 200};
    const int source[] = {3, 2, 3, 2};
    const int expected[] = {1, 2, 3, 2};
    if (fast) {
        scene->beginFastRenderBuild(1);
        for (int i = 0; i < 4; ++i) scene->addFastCell(80, y[i], 0, source[i], CellType::NormalCell);
        scene->replaceFastClockRegions(zones);
        scene->finalizeFastRenderBuild();
    } else {
        scene->restoreClockRegions(zones);
        for (int i = 0; i < 4; ++i) scene->cellItemInserted(new QCADCellItem(80, y[i], 0, source[i]));
    }
    editor.pushUndoSnapshot();
    editor.selectModeButton->click();
    editor.view->setFocus();
    QApplication::processEvents();
    if (fast) scene->selectFastCells(0, 0);
    else for (auto *item : editor.layers.first()) item->setSelected(true);
    assert(scene->selectedItems().size() == 4);
    click(&editor, "editCopy");
    scene->setClockGridVisible(false);
    // On a tiled destination, an insertion tool must not prevent the pasted
    // group from becoming the current selection.
    const auto priorLimit = qgetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    if (fast) qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", "1");
    editor.insertModeButton->click();
    assert(editor.insertModeButton->isChecked() && scene->selectedItems().isEmpty());
    click(&editor, "editPaste");
    assert(editor.selectModeButton->isChecked() && scene->selectedItems().size() == 4);
    if (priorLimit.isNull()) qunsetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    else qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", priorLimit);
    const auto check = [&] {
        for (int i = 0; i < 4; ++i) {
            if (fast) {
                const auto &cell = scene->fastCellsByLayer().first().at(4 + i);
                assert(cell.center() == QPointF(100, y[i] + GRID_SIZE) && cell.phase == expected[i]);
            } else {
                const auto *cell = qgraphicsitem_cast<QCADCellItem *>(editor.layers.first().at(4 + i));
                assert(cell && cell->pos() == QPointF(100, y[i] + GRID_SIZE) && simon::timezone(*cell) == expected[i]);
            }
        }
    };
    check();
    click(&editor, "editUndo");
    assert((fast ? fastCount(&editor) : editor.layers.first().size()) == 4);
    click(&editor, "editRedo");
    check();
}

void checkSparseRendering()
{
    const auto previousCells = qgetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    const auto previousClocks = qgetenv("IFCN_FAST_CLOCK_OVERLAY_ITEM_LIMIT");
    qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", "1");
    qputenv("IFCN_FAST_CLOCK_OVERLAY_ITEM_LIMIT", "1");
    QCADScene scene;
    scene.beginFastRenderBuild(1);
    for (int xy : {-999999960, 1000000040}) {
        scene.addFastCell(xy, xy, 0, 2, CellType::NormalCell);
        scene.addFastClock(xy, xy, 2);
    }
    scene.finalizeFastRenderBuild();
    assert(scene.items().isEmpty());
    // Only two of more than six trillion bins are occupied. Both the
    // overview and export paths must finish without scanning empty space.
    const auto bounds = scene.fastRenderBounds();
    QImage frame(400, 400, QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&frame);
    scene.render(&painter, {}, bounds);
    scene.renderForExport(&painter, {}, bounds);
    // A clipped view spanning more bins than the entire index exercises
    // decoding a negative bin key, including the clock and the cell body.
    scene.render(&painter, {}, QRectF(-1000000960, -1000000960, 2000, 2000));
    painter.end();
    assert(frame.pixelColor(206, 200) != QColor(Qt::white));
    assert(frame.pixelColor(200, 200) != frame.pixelColor(206, 200));
    int count = 0;
    scene.visitTileCells(bounds, [&](const auto &) { ++count; });
    assert(count == 2);
    scene.selectTiledCells(bounds);
    assert(scene.selectedItems().size() == 2);
    if (previousCells.isNull()) qunsetenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT");
    else qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", previousCells);
    if (previousClocks.isNull()) qunsetenv("IFCN_FAST_CLOCK_OVERLAY_ITEM_LIMIT");
    else qputenv("IFCN_FAST_CLOCK_OVERLAY_ITEM_LIMIT", previousClocks);
}

void checkSparseClockPreset()
{
    QCADScene scene;
    scene.beginFastRenderBuild(2);
    scene.addFastCell(1000000140, 240, 0, 0, CellType::NormalCell);
    scene.addFastCell(-60, 9040, 1, 0, CellType::NormalCell);
    scene.addFastClock(40, 12840, 3);
    scene.setFastLayerVisible(1, false);
    scene.finalizeFastRenderBuild();
    int phases[4][4];
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) phases[y][x] = (x + y) % 4;
    assert(scene.countClockSchemePhaseChanges(phases) == 2);
    assert(scene.placeClockScheme(phases));
    // Only two occupied zones and one empty pre-existing zone extend the sheet.
    const auto regions = scene.clockRegions();
    assert(regions.size() == (SCENE_WIDTH / CLOCK_SCHEME_SIZE_5) * (SCENE_HEIGHT / CLOCK_SCHEME_SIZE_5) + 3);
    assert(!scene.placeClockScheme(phases));
    assert(scene.syncCellPhasesToZones() == 2);
    assert(scene.fastCellsByLayer()[0].first().phase == 3);
    assert(scene.fastCellsByLayer()[1].first().phase == 1);
    assert(scene.countClockSchemePhaseChanges(phases) == 0);
    QCADScene edge;
    edge.beginFastRenderBuild(1);
    edge.addFastCell(std::numeric_limits<int>::min(), std::numeric_limits<int>::max(),
                     0, 0, CellType::NormalCell);
    edge.addFastCell(std::numeric_limits<int>::min() + 48, std::numeric_limits<int>::max(),
                     0, 0, CellType::NormalCell);
    edge.finalizeFastRenderBuild();
    const auto expected = edge.countClockSchemePhaseChanges(phases);
    assert(expected == 1);
    assert(edge.placeClockScheme(phases) && edge.syncCellPhasesToZones() == expected);
    assert(edge.countClockSchemePhaseChanges(phases) == 0);
}

void checkLayeredReload(const QString &path, bool large)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1200, 760);
    editor.show();
    editor.enterManualDesign();
    for (int i = 1; i < 3; ++i) assert(QMetaObject::invokeMethod(&editor, "slotAddLayer"));
    auto *scene = editor.scene;
    auto *view = editor.view;
    const QPoint site(100, 100);
    const CellType types[]{CellType::NormalCell, CellType::VerticalCell, CellType::CrossoverCell};
    const auto wire = qca_tile::sites(qca_tile::Kind::Wire);
    scene->beginFastRenderBuild(3);
    for (int i = 0; i < 3; ++i) scene->addFastCell(site.x(), site.y(), i, i, types[i]);
    if (large) {
        for (int i = 0; i < 20000; ++i)
            scene->addFastCell(400 + i % 200 * GRID_SIZE, 400 + i / 200 * GRID_SIZE, 0, 0, types[0]);
        // A third-party edit can leave a declaration behind after moving a
        // wire off-grid. Only the exact wire should be restored.
        for (int x : {5040, 5240}) {
            for (const auto &part : wire) {
                const QPointF pos = QPointF(x == 5040 ? x : x + 0.125, 40) + part.offset * GRID_SIZE;
                QCADCellItem item(pos.x(), pos.y(), 0, 0, part.type);
                scene->addFastCell(QCADScene::FastCellRecord::fromItem(item, pos, 0));
            }
            scene->declaredTiles.insert({0, x, 40}, {qca_tile::Kind::Wire});
        }
        simon::QCACell probe;
        probe.x = 160.125;
        probe.y = 160.375;
        probe.width = 17.625;
        probe.function = simon::FCNCellFunction::INPUT;
        probe.name = "probe";
        probe.dots = {{{164.75, 156, 4.25}, {164.75, 165}, {156, 165}, {156, 156}}};
        scene->addFastCell(QCADScene::FastCellRecord::fromItem(QCADCellItem(probe), {probe.x, probe.y}, 0));
        scene->addFastCell(12540, 10040, 1, 0, CellType::NormalCell);
        scene->addFastClock(15440, 10440, 3);
    }
    scene->finalizeFastRenderBuild();
    QTimer::singleShot(0, [path] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        dialog->selectFile(path);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    bool saved = false;
    assert(QMetaObject::invokeMethod(&editor, "slotSaveAs", Q_RETURN_ARG(bool, saved)) && saved);
    bool processedEvents = false;
    if (large) QTimer::singleShot(0, &editor, [&] {
        processedEvents = true;
        assert(!editor.loadFile(path, false)); // Reject a second load during parsing.
    });
    assert(editor.loadFile(path, false));
    assert(processedEvents == large && scene->usesFastCells() == large);
    editor.selectModeButton->click();
    view->setPreviewMode(PreviewMode::Cells);
    view->setCanvasScale(1.0, view->viewport()->rect().center());
    view->centerOn(site);
    QApplication::processEvents();
    if (large) {
        const int count = 20005 + 2 * wire.size();
        assert(scene->items().size() <= 1 && fastCount(&editor) == count);
        assert(scene->declaredTiles.size() == 1 && scene->declaredTiles.contains({0, 5040, 40}));
        assert(scene->clockRegions().size() == 1 && scene->clockRegions().first().phase == 3);
        const auto &probe = scene->fastCellsByLayer().first().last();
        assert(probe.name == "probe" && probe.type == CellType::InputCell);
        assert(probe.center() == QPointF(160.125, 160.375) && probe.details && probe.details->importedCell);
        const auto &model = *probe.details->importedCell;
        assert(model.width == 17.625 && model.dots[0].diameter == 4.25 && model.dots[0].x == 4.625);
        QFile malformed(path + ".broken.qca");
        assert(malformed.open(QIODevice::WriteOnly) && malformed.resize(9 * 1024 * 1024));
        malformed.close();
        assert(!editor.loadFile(malformed.fileName(), false));
        assert(editor.currentFilePath() == path && fastCount(&editor) == count && !editor.isWindowModified());
    }

    const auto gesture = [&](QPoint from, QPoint to) {
        const auto send = [&](QEvent::Type type, QPoint point, Qt::MouseButton button, Qt::MouseButtons buttons) {
            const auto pos = view->mapFromScene(point);
            QMouseEvent event(type, pos, view->viewport()->mapToGlobal(pos), button, buttons, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &event);
        };
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        if (to != from) send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        QApplication::processEvents();
        const auto selected = scene->selectedItems();
        const int active = editor.layerComboBox->currentIndex();
        assert(selected.size() == 1 && selected.first()->zValue() == active);
        const auto *cell = qgraphicsitem_cast<QCADCellItem *>(selected.first());
        assert(cell && cell->getCellType() == types[active] && simon::timezone(*cell) == active);
    };
    for (int i : {0, 1, 2, 0}) {
        editor.layerComboBox->setCurrentIndex(i);
        gesture(site, site);
        // All three cells share a center. The active one must remain visibly
        // selected even when opaque cells on other layers cover it.
        const QRect area(view->mapFromScene(site) - QPoint(10, 10), QSize(21, 21));
        const auto frame = view->viewport()->grab(area).toImage();
        int red = 0;
        for (int y = 0; y < frame.height(); ++y)
            for (int x = 0; x < frame.width(); ++x) {
                const auto color = frame.pixelColor(x, y);
                if (color.red() > 245 && color.green() < 60 && color.blue() < 60) ++red;
            }
        assert(red > 0);
        const auto selected = scene->selectedItems();
        const int other = (i + 1) % 3;
        for (auto state : {Qt::Unchecked, Qt::Checked}) {
            editor.layerComboBox->GetItem(other)->setCheckState(state);
            assert(QMetaObject::invokeMethod(editor.layerComboBox, "slotVisible", Q_ARG(int, other)));
            assert(scene->selectedItems() == selected && action(&editor, "editDelete")->isEnabled());
        }
    }
    const auto occupied = [&](int layer) {
        if (large) return scene->isFastCellOccupied(layer, site.x(), site.y());
        return !editor.layers[layer].isEmpty() && editor.layers[layer].first()->pos() == site;
    };
    scene->clearSelection();
    gesture(site - QPoint(25, 25), site + QPoint(25, 25));
    click(&editor, "editDelete");
    assert(!occupied(0) && occupied(1) && occupied(2));
    click(&editor, "editUndo");
    assert(occupied(0) && occupied(1) && occupied(2));
    gesture(site, site + QPoint(GRID_SIZE, 0));
    assert(!occupied(0) && occupied(1) && occupied(2));

    // Layer visibility and activation changed after the last design edit.
    // Deleting the active middle layer must not lose that view on undo.
    auto *combo = editor.layerComboBox;
    combo->setCurrentIndex(1);
    combo->GetItem(2)->setCheckState(Qt::Unchecked);
    assert(QMetaObject::invokeMethod(combo, "slotVisible", Q_ARG(int, 2)));
    action(&editor, "deleteCellLayer")->trigger();
    for (int i = 0; i < 2; ++i) {
        assert(editor.layers.size() == 2 && !scene->isFastLayerVisible(1));
        click(&editor, "editUndo");
        assert(editor.layers.size() == 3 && combo->currentIndex() == 1);
        assert(occupied(1) && occupied(2) && scene->isFastLayerVisible(1));
        assert(combo->GetItem(2)->checkState() == Qt::Unchecked && !scene->isFastLayerVisible(2));
        if (!large) assert(!editor.layers.at(2).first()->isVisible());
        gesture(site, site);
        if (!i) click(&editor, "editRedo");
    }
    combo->setCurrentIndex(0);
    combo->GetItem(2)->setCheckState(Qt::Checked);
    assert(QMetaObject::invokeMethod(combo, "slotVisible", Q_ARG(int, 2)));

    if (large) {
        // The preset should retain the off-sheet clock and also cover the
        // previously unclocked remote cell on the hidden layer.
        editor.layerComboBox->GetItem(1)->setCheckState(Qt::Unchecked);
        assert(QMetaObject::invokeMethod(editor.layerComboBox, "slotVisible", Q_ARG(int, 1)));
        int phases[4][4];
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) phases[y][x] = (x + y) % 4;
        const int changes = scene->countClockSchemePhaseChanges(phases);
        assert(changes > 0 && scene->placeClockScheme(phases));
        assert(scene->syncCellPhasesToZones() == changes);
        const auto remotePhase = [&] { return scene->fastCellsByLayer().at(1).last().phase; };
        const auto checkPreset = [&] {
            assert(remotePhase() == 1 && scene->countClockSchemePhaseChanges(phases) == 0);
            const auto regions = scene->clockRegions();
            assert(regions.last().x == 15440 && regions.last().y == 10440 && regions.last().phase == 2);
        };
        checkPreset();
        click(&editor, "editUndo");
        assert(remotePhase() == 0 && scene->clockRegions().size() == 1);
        click(&editor, "editRedo");
        checkPreset();
        assert(QMetaObject::invokeMethod(&editor, "slotSave", Q_RETURN_ARG(bool, saved)) && saved);
        assert(editor.loadFile(path, false));
        checkPreset();
    }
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
    checkSparseClockPreset();
    checkSparseRendering();
    checkCrossingPaintOrder(false);
    checkCrossingPaintOrder(true);
    checkPortInsertion(false);
    checkPortInsertion(true);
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
    checkPhasePaste(false);
    checkPhasePaste(true);
    checkPortsAndGraphics(dir.filePath("ports.qca"));
    MainWindow workspaceEditor;
    workspaceEditor.disableStartupRestore();
    workspaceEditor.resize(1360, 830);
    workspaceEditor.show();
    workspaceEditor.activateWindow();
    app.processEvents();
    checkPhaseSelection(&workspaceEditor);
    checkWorkspaceScreenshot(&workspaceEditor, dir);
    checkLayeredReload(dir.filePath("small-layers.qca"), false);
    checkStandaloneOpen(dir.filePath("small-layers.qca"));
    checkLayeredReload(dir.filePath("large-layers.qca"), true);
}
