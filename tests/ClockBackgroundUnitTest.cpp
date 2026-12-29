#include "ui/mainwindow/MainWindow.h"
#include "ui/UiScale.h"
#include "ui/items/QCAPalette.h"
#include "ui/widgets/CircuitSchematicView.h"
#include "layout/LayoutPaths.h"

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QEventLoop>
#include <QFile>
#include <QGraphicsRectItem>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSimpleTextItem>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTableWidget>
#include <QTimer>
#include <cassert>
#include <optional>

namespace {
void clickCanvas(QCADScene *scene, int x, int y)
{
    QGraphicsSceneMouseEvent press(QEvent::GraphicsSceneMousePress);
    press.setButton(Qt::LeftButton);
    press.setButtons(Qt::LeftButton);
    press.setScenePos(QPointF(x, y));
    QApplication::sendEvent(scene, &press);
    QApplication::processEvents();
}

void checkManualPlacement()
{
    QCADScene scene;
    scene.setSceneRect(-1000, -1000, 3000, 3000);
    scene.setEditMode(EditMode::Insert);
    scene.setCurrentClockIndex(1);
    QVector<QCADCellItem *> cells;
    QObject::connect(&scene, &QCADScene::cellItemInserted, &scene, [&](QCADCellItem *cell) {
        cell->setZValue(simon::layer_index(*cell));
        scene.addItem(cell);
        scene.placeCellLabels(cell);
        cells.append(cell);
    });
    // The first zone crosses the spatial index boundary at x = 800.
    scene.restoreClockRegions({{780, 740, 2}, {880, 740, 3}});
    clickCanvas(&scene, 800, 740);
    assert(cells.size() == 1 && simon::timezone(*cells.last()) == 2);
    scene.setClockGridVisible(false);
    clickCanvas(&scene, 800, 740);
    assert(cells.size() == 1);
    scene.setCurrentLayerIndex(1);
    clickCanvas(&scene, 800, 740);
    assert(cells.size() == 2 && simon::timezone(*cells.last()) == 2);
    assert(scene.clockZoneRectAt({830, 740}).center() == QPointF(880, 740));
    clickCanvas(&scene, 840, 740);
    assert(simon::timezone(*cells.last()) == 3);

    // Importers can add individual items directly while zones are hidden.
    auto *clock = new QCADClockScheme(0);
    clock->setPos(-20, -20);
    clock->setZValue(-1);
    scene.addItem(clock);
    assert(!clock->isVisible());
    clickCanvas(&scene, 0, 0);
    assert(simon::timezone(*cells.last()) == 0);
    scene.setClockGridVisible(true);
    assert(clock->isVisible());
    scene.setClockGridVisible(false);
    scene.restoreClockRegions({{-20, -20, 3}});
    clickCanvas(&scene, -20, 0);
    assert(simon::timezone(*cells.last()) == 3);
    clickCanvas(&scene, 820, 740);
    assert(simon::timezone(*cells.last()) == 1);
    scene.clearPhaseRecord();
    clickCanvas(&scene, 20, 0);
    assert(simon::timezone(*cells.last()) == 1);

    // A plain cell still moves an overlapping neighbour's automatic label.
    scene.setItemType(CellType::InputCell);
    clickCanvas(&scene, 400, 400);
    auto *label = cells.last()->nameLabel;
    assert(label && label->sceneBoundingRect().contains(QPointF(420, 400)));
    scene.setItemType(CellType::NormalCell);
    clickCanvas(&scene, 420, 400);
    assert(!label->sceneBoundingRect().intersects(cells.last()->sceneBoundingRect()));
    assert(!cells.last()->acceptHoverEvents());
}

// A missing phase means blank canvas. An existing, unassigned zone has phase -1.
void rightClickZone(QCADScene *scene, int x, std::optional<int> phase, const QString &command)
{
    bool opened = false;
    QTimer::singleShot(0, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        assert(menu && menu->objectName() == "clockZoneMenu");
        opened = true;
        const auto actions = menu->actions();
        const auto named = [&](const QString &id) -> QAction * {
            for (auto *action : actions)
                if (action->objectName() == id) return action;
            return nullptr;
        };
        if (scene->isClockGridVisible()) {
            for (int i = -1; i < 4; ++i) {
                auto *action = named(i < 0 ? "unsetZonePhase" : QString("setZonePhase%1").arg(i));
                assert(action && action->isCheckable() && action->isVisible());
                if (phase) assert(action->isChecked() == (*phase == i));
            }
            auto *remove = named("deleteClockZone");
            assert(phase ? remove && actions.last() == remove : !remove);
        } else {
            assert(actions.size() == 1 && named("showClockZones"));
        }
        if (!command.isEmpty()) {
            auto *action = named(command);
            assert(action && action->isEnabled() && action->isVisible());
            menu->setActiveAction(action);
        }
        QKeyEvent key(QEvent::KeyPress, command.isEmpty() ? Qt::Key_Escape : Qt::Key_Return,
                      Qt::NoModifier);
        QApplication::sendEvent(menu, &key);
        if (menu->isVisible()) menu->close(); // Never leave exec() waiting on a failed selection.
    });
    QGraphicsSceneMouseEvent press(QEvent::GraphicsSceneMousePress);
    press.setButton(Qt::RightButton);
    press.setButtons(Qt::RightButton);
    press.setScenePos(QPointF(x, 740));
    QApplication::sendEvent(scene, &press);
    assert(opened);
}

void checkRoutedClockPalette()
{
    CircuitSchematicView view;
    // A node outside the supplied clock grid gets an unassigned zone.
    view.setCircuit("clock palette", {{0, "A", "input", {4, 0}}}, {},
                    {{{0, 0}, 0}, {{1, 0}, 1}, {{2, 0}, 2}, {{3, 0}, 3}});
    QImage image(800, 180, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    view.scene()->render(&painter);
    painter.end();
    // Count solid fills rather than sampling a font- or DPI-dependent position.
    QHash<QRgb, int> counts;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            ++counts[image.pixel(x, y)];
    for (int phase = -1; phase < 4; ++phase)
        assert(counts.value(qca_palette::zone(phase).rgb()) > 1000);
}

void checkLogicPreview(const QDir &benchmarks)
{
    CircuitSchematicView view;
    bool available = false;
    QObject::connect(&view, &CircuitSchematicView::circuitAvailable, &view,
                     [&](bool visible) { available = visible; });
    // One output is an alias feeding a second, deeper output. Both output
    // ports must stay on the right without reversing any internal connection.
    assert(view.previewSource("module multi(input a, input b, output y, output z);"
                              "assign y = a; assign z = y & b; endmodule"));
    assert(available);
    QSet<qreal> inputX, outputX;
    QVector<qreal> internalX;
    for (auto *item : view.scene()->items()) {
        const auto text = item->toolTip();
        if (text.endsWith("\ninput")) inputX.insert(item->pos().x());
        else if (text.endsWith("\noutput")) outputX.insert(item->pos().x());
        else if (text.startsWith('#')) internalX.append(item->pos().x());
    }
    assert(inputX.size() == 1 && outputX.size() == 1 && internalX.size() == 2);
    for (auto x : internalX) assert(*inputX.begin() < x && x < *outputX.begin());
    const auto read = [&](const QString &name) {
        QFile file(benchmarks.filePath(name));
        assert(file.open(QIODevice::ReadOnly));
        return QString::fromUtf8(file.readAll());
    };
    assert(view.previewSource(read("SEQUENTIAL/rtl_v/toggle_ff_cut.v"), true));
    const auto larger = read("IWLS93/rd84.v");
    assert(!view.previewSource(larger) && !available);
    assert(view.previewSource(larger, true) && available);
    assert(!view.previewSource("module partial;", true) && !available && view.scene()->items().isEmpty());
}

QString singlePhaseCode(const QTableWidget *table, int period)
{
    assert(table->rowCount() == 1 && table->columnCount() == 1 && table->item(0, 0));
    const auto text = table->item(0, 0)->text();
    assert(text.startsWith("0x") && text.count('\n') == period);
    return text.section('\n', 0, 0);
}

void checkPeriodicPhaseCodes(MainWindow &window)
{
    // Both edges of this offset 2DDWave grid end in partial 4x4 blocks.
    const auto wave = [](int period) {
        QVector<QCADScene::ClockRegionRecord> regions;
        for (int y = 0; y < 6; ++y)
            for (int x = 0; x < 9; ++x)
                regions.append({740 + x * 100, 240 + y * 100, (x + y) % period});
        return regions;
    };
    auto regions = wave(4);
    window.scene->restoreClockRegions(regions);
    window.encodeClockPhasesAction->trigger();
    auto *table = window.phaseCodecTable;
    const auto code = singlePhaseCode(table, 4);
    assert(code == "0xe4394e93");
    window.phaseCodecShowAllButton->click();
    int labels = 0;
    bool fullGrid = false;
    for (auto *item : window.scene->items()) {
        if (auto *label = qgraphicsitem_cast<QGraphicsSimpleTextItem *>(item))
            labels += label->text().contains(code);
        if (auto *overlay = qgraphicsitem_cast<QGraphicsRectItem *>(item))
            fullGrid |= overlay->rect() == QRectF(690, 190, 900, 600);
    }
    assert(labels == 1 && fullGrid);
    window.phaseCodecShowAllButton->click();
    QTemporaryDir output;
    QFile svg(output.filePath("period.svg"));
    assert(output.isValid() && window.exportStructure3DLayout(svg.fileName()) && svg.open(QIODevice::ReadOnly));
    const auto data = svg.readAll();
    assert(data.count("0x") == 1 && data.contains(code.toLatin1()));

    rightClickZone(window.scene, 1540, 1, "setZonePhase2");
    assert(table->rowCount() == 2 && table->columnCount() == 3);
    assert(table->item(1, 2) && table->item(1, 2)->text().startsWith("0x00020000"));
    rightClickZone(window.scene, 1540, 2, "setZonePhase1");
    assert(singlePhaseCode(table, 4) == code);
    regions.removeAt(4 * 9 + 4); // A missing zone must remain distinct from phase 0.
    window.scene->restoreClockRegions(regions);
    assert(table->rowCount() == 2 && table->columnCount() == 3);
    window.scene->restoreClockRegions(wave(3));
    assert(singlePhaseCode(table, 3) == "0x240912");
}

void checkPhaseCodes()
{
    MainWindow window;
    window.disableStartupRestore();
    window.resize(1920, 960);
    window.show();
    QApplication::processEvents();
    auto *workspace = window.findChild<QToolButton *>("workspaceEncodeButton");
    auto *panel = window.findChild<QToolButton *>("phaseCodecEncodeButton");
    assert(workspace && panel && workspace->defaultAction() == panel->defaultAction());
    auto *bar = window.findChild<QToolBar *>("workspaceToolBar");
    assert(bar && bar->isAncestorOf(workspace) && workspace->isVisible());
    assert(!workspace->menu() && !window.findChild<QToolButton *>("moreLayoutTools"));
    assert(workspace->toolTip().contains("3×3") && workspace->toolTip().contains("4×4"));
    workspace->click();
    assert(window.phaseCodecStatusLabel->text().contains("clock scheme"));
    window.scene->restoreClockRegions({{740, 740, 2}, {840, 740, 3}});
    const bool modified = window.isWindowModified();
    panel->click();
    auto *table = window.phaseCodecTable;
    singlePhaseCode(table, 4);
    table->cellClicked(0, 0);
    window.phaseCodecCancelButton->click();
    assert(!table->rowCount() && window.scene->clockRegions().size() == 2);
    auto *structure = bar->findChild<QToolButton *>("workspaceStructureButton");
    assert(structure && structure->isVisible() && !structure->menu());
    window.structure3DDock->hide();
    structure->click();
    assert(window.structure3DDock->isVisible());
    auto *shorten = bar->findChild<QAbstractButton *>("workspaceIoContractCheckBox");
    assert(shorten && shorten->isVisible() && shorten->isCheckable());
    shorten->click();
    assert(!shorten->isChecked()); // No wires to contract on this empty canvas.
    assert(window.isWindowModified() == modified);
    checkPeriodicPhaseCodes(window);
}

void checkGridControls(bool mapped, bool useOverlay)
{
    // Force the same viewport rendering path used by large mapped circuits.
    qputenv("IFCN_FAST_CLOCK_OVERLAY_ITEM_LIMIT", useOverlay ? "10" : "1");
    MainWindow window;
    window.disableStartupRestore();
    window.resize(1440, 840);
    window.show();
    QApplication::processEvents();
    auto *scene = window.scene;
    auto *view = window.view;
    auto *bar = window.findChild<QToolBar *>("workspaceToolBar");
    const auto button = [&](const char *name) {
        auto *action = window.findChild<QAction *>(name);
        auto *tool = qobject_cast<QToolButton *>(bar->widgetForAction(action));
        assert(tool && tool->isVisible() && tool->isCheckable());
        return tool;
    };
    auto *grid = button("cellGrid");
    auto *zones = button("clockZones");
    assert(!grid->isChecked() && zones->isChecked() && zones->menu());
    const bool modified = window.isWindowModified();
    grid->click();
    QApplication::processEvents();
    assert(view->isCellGridVisible() && !view->findChild<QWidget *>("startPanel")->isVisible());

    if (mapped) {
        scene->beginFastRenderBuild(1);
        scene->addFastClock(740, 740, 2);
        scene->addFastClock(840, 740, 3);
        scene->finalizeFastRenderBuild();
        assert(scene->items().isEmpty() == !useOverlay);
    } else {
        scene->restoreClockRegions({{740, 740, 2}, {840, 740, 3}});
    }
    view->resetTransform();
    view->centerOn(740, 740);
    const auto image = [&] {
        QApplication::processEvents();
        return view->viewport()->grab().toImage();
    };
    const auto center = [&](const QImage &frame) {
        return frame.pixelColor(view->mapFromScene(740, 740) * frame.devicePixelRatio());
    };
    const auto hasGridLine = [&](const QImage &frame) {
        // The cosmetic pen draws one physical pixel halfway between cells.
        // At fractional DPR, Qt can rasterize it beside the rounded coordinate.
        const auto p = view->mapFromScene(750, 740) * frame.devicePixelRatio();
        const auto background = center(frame);
        for (int dx = -1; dx <= 1; ++dx)
            if (frame.pixelColor(p.x() + dx, p.y()) != background) return true;
        return false;
    };
    const auto both = image();
    assert(center(both) == QColor(CLOCK_ZONE_2) && hasGridLine(both));
    zones->click();
    const auto lines = image();
    assert(center(lines) == Qt::white && hasGridLine(lines));
    QImage exported(100, 100, QImage::Format_RGB32);
    QPainter painter(&exported);
    scene->renderForExport(&painter, exported.rect(), QRectF(690, 690, 100, 100));
    painter.end();
    assert(exported.pixelColor(60, 50) == Qt::white);
    grid->click();
    const auto blank = image();
    assert(center(blank) == Qt::white && !hasGridLine(blank));
    zones->click();
    const auto shaded = image();
    assert(center(shaded) == QColor(CLOCK_ZONE_2) && !hasGridLine(shaded));
    rightClickZone(scene, 956, std::nullopt, {}); // Cancel creation on blank canvas.
    zones->click();
    assert(!scene->isClockGridVisible());
    rightClickZone(scene, 740, 2, "showClockZones");
    assert(zones->isChecked() && scene->isClockGridVisible());
    assert(scene->clockRegions().size() == 2 && window.isWindowModified() == modified);
    assert(!window.findChild<QAction *>("editUndo")->isEnabled());

    // Display settings must not override the phase of inserted cells.
    zones->click();
    window.insertModeButton->click();
    clickCanvas(scene, 740, 740);
    const auto phase = [&] {
        return mapped ? scene->fastCellsByLayer().at(0).at(0).phase
                      : simon::timezone(*static_cast<QCADCellItem *>(window.layers.at(0).at(0)));
    };
    assert(phase() == 2);
    clickCanvas(scene, 740, 740);
    assert((mapped ? scene->fastCellsByLayer().at(0).size() : window.layers.at(0).size()) == 1);
    window.selectModeButton->click();
    auto *cell = scene->itemAt(QPointF(740, 740), QTransform());
    assert(cell && cell->type() == QCADCellItem::Type);
    cell->setSelected(true);
    cell->setPos(840, 740);
    QGraphicsSceneMouseEvent release(QEvent::GraphicsSceneMouseRelease);
    release.setButton(Qt::LeftButton);
    release.setScenePos(cell->pos());
    QApplication::sendEvent(scene, &release);
    assert(phase() == 3);
    auto *undo = window.findChild<QAction *>("editUndo");
    undo->trigger();
    assert(phase() == 2 && !zones->isChecked());

    auto *place = zones->menu()->findChild<QAction *>("placeClockZone");
    assert(place);
    place->trigger();
    assert(zones->isChecked());
    window.clockComboBox->setCurrentIndex(1);
    clickCanvas(scene, 740, 740);
    assert(scene->clockRegions().size() == 2 && scene->clockRegions().first().phase == 1);
    assert(phase() == 1);
    undo->trigger();
    assert(phase() == 2 && scene->clockRegions().first().phase == 2);

    assert(!window.selectModeButton->isChecked());
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(view, &escape);
    assert(window.selectModeButton->isChecked());

    rightClickZone(scene, 740, 2, "setZonePhase3");
    assert(phase() == 3 && scene->clockRegions().first().phase == 3);
    // Synchronizing a cell-level override is explicit and undoable.
    cell = scene->itemAt(QPointF(740, 740), QTransform());
    assert(cell && cell->type() == QCADCellItem::Type);
    cell->setSelected(true);
    window.clockComboBox->setCurrentIndex(0);
    assert(phase() == 0);
    auto *sync = zones->menu()->findChild<QAction *>("syncZonePhases");
    assert(sync && sync->isEnabled());
    sync->trigger();
    assert(phase() == 3 && window.clockComboBox->currentIndex() == 0);
    undo->trigger();
    assert(phase() == 0);
    undo->trigger();
    assert(phase() == 3);
    rightClickZone(scene, 740, 3, "unsetZonePhase");
    assert(phase() == 3 && scene->clockRegions().first().phase == -1);
    rightClickZone(scene, 740, -1, "deleteClockZone");
    assert(phase() == 3 && scene->clockRegions().size() == 1 && scene->clockRegions().first().x == 840);
    undo->trigger();
    assert(phase() == 3 && scene->clockRegions().first().phase == -1);
    undo->trigger();
    assert(phase() == 3 && scene->clockRegions().first().phase == 3);
    undo->trigger();
    assert(phase() == 2 && scene->clockRegions().first().phase == 2);

    rightClickZone(scene, 956, std::nullopt, "setZonePhase0");
    const auto created = scene->clockRegions();
    assert(created.size() == 3 && created.last().x == 940 && created.last().y == 740);
    assert(created.last().phase == 0 && phase() == 2);
    undo->trigger();
    assert(scene->clockRegions().size() == 2);
    rightClickZone(scene, 840, 3, "deleteClockZone");
    assert(scene->clockRegions().size() == 1 && scene->clockRegions().first().x == 740);
    undo->trigger();
    assert(scene->clockRegions().size() == 2);
    qunsetenv("IFCN_FAST_CLOCK_OVERLAY_ITEM_LIMIT");
}

void checkSchemePhaseUpdates()
{
    MainWindow window;
    window.disableStartupRestore();
    window.resize(1440, 840);
    window.show();
    QApplication::processEvents();
    window.enterManualDesign();
    auto *zones = window.findChild<QToolButton *>("clockZoneButton");
    auto *undo = window.findChild<QAction *>("editUndo");
    auto *redo = window.findChild<QAction *>("editRedo");
    assert(zones && zones->menu() && undo && redo);
    const auto apply = [&](const QString &name, QMessageBox::StandardButton choice, bool toolbar = false) {
        bool prompted = false;
        QObject guard;
        QTimer::singleShot(0, &guard, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box) return;
            assert(choice != QMessageBox::NoButton && box->objectName() == "syncClockSchemePhases");
            assert(box->defaultButton() == box->button(QMessageBox::No) && box->button(choice));
            prompted = true;
            box->button(choice)->click();
        });
        if (toolbar) {
            for (auto *action : zones->menu()->actions())
                if (action->text() == name) action->trigger();
        } else {
            for (auto *button : window.clockSchemeGroup->buttons())
                if (button->text() == name) button->click();
        }
        assert(prompted == (choice != QMessageBox::NoButton));
    };
    apply("USE", QMessageBox::NoButton);
    undo->trigger();
    assert(window.scene->clockRegions().isEmpty());

    window.clockComboBox->setCurrentIndex(0);
    window.insertModeButton->click();
    clickCanvas(window.scene, 140, 140);
    window.slotAddLayer();
    clickCanvas(window.scene, 240, 140);
    window.layerComboBox->GetItem(0)->setCheckState(Qt::Unchecked);
    assert(QMetaObject::invokeMethod(window.layerComboBox, "slotVisible", Q_ARG(int, 0)));
    window.setDirty(false);
    const auto check = [&](const QString &scheme, int first, int second) {
        auto *selected = window.clockSchemeGroup->checkedButton();
        assert(scheme.isEmpty() ? !selected : selected && selected->text() == scheme);
        assert(window.scene->clockRegions().isEmpty() == scheme.isEmpty());
        assert(window.layers.size() == 2 && window.layers[0].size() == 1 && window.layers[1].size() == 1);
        assert(!window.layers[0].first()->isVisible());
        assert(simon::timezone(*static_cast<QCADCellItem *>(window.layers[0].first())) == first);
        assert(simon::timezone(*static_cast<QCADCellItem *>(window.layers[1].first())) == second);
    };
    apply("2DDWave", QMessageBox::Yes, true);
    check("2DDWave", 2, 3);
    assert(window.isWindowModified());
    undo->trigger();
    check({}, 0, 0);
    assert(!window.isWindowModified());
    redo->trigger();
    check("2DDWave", 2, 3);
    apply("RES", QMessageBox::Cancel);
    check("2DDWave", 2, 3);
    apply("ONE-D", QMessageBox::No);
    check("ONE-D", 2, 3);
    apply("ONE-D", QMessageBox::Yes);
    check("ONE-D", 1, 2);
    apply("ONE-D", QMessageBox::NoButton);
    undo->trigger();
    check("ONE-D", 2, 3);
    undo->trigger();
    check("2DDWave", 2, 3);
}

void checkManualTemplates()
{
    const int zoom = UiScale::percent();
    UiScale::setPercent(140);
    MainWindow window;
    window.disableStartupRestore();
    window.resize(1728, 950);
    window.show();
    QApplication::processEvents();
    auto *view = window.view;
    view->findChild<QPushButton *>("newDesign")->click();
    window.toolBox->setCurrentIndex(2);
    QApplication::processEvents();
    view->setCanvasScale(0.74, view->viewport()->rect().center());
    QApplication::processEvents();
    const auto transform = view->viewportTransform();
    assert(qFuzzyCompare(transform.m11(), 0.74));

    const QColor colors[] = {CLOCK_ZONE_0, CLOCK_ZONE_1, CLOCK_ZONE_2, CLOCK_ZONE_3};
    auto *zones = window.findChild<QToolButton *>("clockZoneButton");
    assert(zones && zones->menu());
    const auto check = [&](const QString &name, const fcngraph::Pattern (*pattern)[4], bool fromToolbar) {
        if (fromToolbar) {
            for (auto *action : zones->menu()->actions())
                if (action->text() == name) action->trigger();
        } else {
            for (auto *button : window.clockSchemeGroup->buttons())
                if (button->text() == name) button->click();
        }
        QApplication::processEvents();
        const auto *selected = window.clockSchemeGroup->checkedButton();
        assert(selected && selected->text() == name);
        assert(view->viewportTransform() == transform);

        const auto phase = [pattern](int x, int y) {
            return pattern ? pattern[y % 4][x % 4].value - 1 : x % 4;
        };
        // The old template stopped just before (5000, 4000), leaving three
        // quadrants of a new design blank. Sample tile centers across all four.
        const auto frame = view->viewport()->grab().toImage();
        for (int y = 37; y <= 42; ++y) {
            for (int x = 46; x <= 53; ++x) {
                const auto p = view->mapFromScene(40 + 100 * x, 40 + 100 * y);
                assert(view->viewport()->rect().contains(p));
                assert(frame.pixelColor(p * frame.devicePixelRatio()) == colors[phase(x, y)]);
            }
        }

        // This lower-right tile has a nonzero phase in all four templates.
        assert(phase(53, 42) != 0);
        window.clockComboBox->setCurrentIndex(0);
        window.insertModeButton->click();
        clickCanvas(window.scene, 5340, 4240);
        assert(window.layers.first().size() == 1);
        const auto *cell = static_cast<QCADCellItem *>(window.layers.first().first());
        assert(simon::timezone(*cell) == phase(53, 42));
        window.findChild<QAction *>("editUndo")->trigger();
        assert(window.layers.first().isEmpty());
    };
    for (const bool fromToolbar : {false, true}) {
        check("ONE-D", nullptr, fromToolbar);
        check("2DDWave", fcngraph::tdd_pattern, fromToolbar);
        check("USE", fcngraph::use_pattern, fromToolbar);
        check("RES", fcngraph::res_pattern, fromToolbar);
    }
    auto *undo = window.findChild<QAction *>("editUndo");
    auto *redo = window.findChild<QAction *>("editRedo");
    undo->trigger();
    assert(window.clockSchemeGroup->checkedButton()->text() == "USE");
    redo->trigger();
    assert(window.clockSchemeGroup->checkedButton()->text() == "RES");
    zones->menu()->actions().last()->trigger();
    assert(window.scene->clockRegions().isEmpty());
    undo->trigger();
    assert(window.clockSchemeGroup->checkedButton()->text() == "RES");
    assert(!window.scene->clockRegions().isEmpty() && view->viewportTransform() == transform);
    UiScale::setPercent(zoom);
}

void runLayout(MainWindow &window, const QString &source, const LayoutOptions &options)
{
    auto *handler = window.layoutHandler();
    QEventLoop loop;
    bool finished = false;
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
        finished = true;
        loop.quit();
    });
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [](const QString &reason) {
        qFatal("GA layout failed: %s", qPrintable(reason));
    });
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    handler->runLayout(source, options);
    if (!finished) loop.exec();
    assert(finished);
}

QPoint readPair(const QString &text, const QString &pattern)
{
    const auto match = QRegularExpression(pattern).match(text);
    assert(match.hasMatch());
    return {match.captured(1).toInt(), match.captured(2).toInt()};
}

void checkBackground(MainWindow &window, const LayoutOptions &options, CLOCK_SCHEME scheme,
                     bool archivedExample = false)
{
    const auto *selection = window.clockSchemeGroup->checkedButton();
    assert(selection && selection->text() == options.clockScheme);
    auto *mapping = window.findChild<GateLevelMapping *>();
    assert(mapping && mapping->metadata.value("clock scheme") == options.clockScheme);
    const auto &metadata = mapping->metadata;
    auto *table = window.layoutInfoTable;
    auto nodes = table->findItems("Nodes", Qt::MatchExactly);
    auto gates = table->findItems("Gates", Qt::MatchExactly);
    assert(nodes.size() == 1 && nodes.first()->row() <= 2);
    assert(gates.size() == 1 && gates.first()->row() == nodes.first()->row() + 1);
    assert(table->item(nodes.first()->row(), 1)->text().toInt() == mapping->nodes.size());
    int logicCount = 0;
    for (const auto &node : mapping->nodes)
        if (node.type == "and" || node.type == "or" || node.type == "not" || node.type == "maj")
            ++logicCount;
    assert(logicCount > 0 && logicCount < mapping->nodes.size());
    assert(table->item(gates.first()->row(), 1)->text().toInt() == logicCount);
    assert(table->findItems("Clock matrix", Qt::MatchExactly).size() == (mapping->clockPeriodSize() ? 1 : 0));
    int row = 0;
    while (row < table->rowCount() && table->item(row, 0)->text() != "Clock scheme") ++row;
    assert(row < table->rowCount() && table->item(row, 1)->text() == options.clockScheme);

    const auto size = readPair(metadata.value("layout area"), R"(width: (\d+), height: (\d+))");
    QPoint crop, offset;
    if (archivedExample) {
        crop = readPair(metadata.value("fixed clock template original origin"), R"(\((\d+),\s*(\d+)\))");
    } else {
        assert(metadata.value("grid mode") == (options.automaticGrid ? "Automatic" : "Manual"));
        crop = readPair(metadata.value("phase origin"), R"(top-left=\((\d+),(\d+)\))");
        offset = readPair(metadata.value("pattern offset"), R"(^(\d+),(\d+)$)");
        if (!options.automaticGrid) {
            assert(offset.isNull());
            assert(metadata.value("grid trials") == "1");
        }
    }
    GridChessboard board(scheme, {0, 0}, {4, 4});
    board.setPatternOffset(offset.x(), offset.y());

    // A mapped tile contains 5 x 5 cells on a 20-unit pitch. The first cell
    // is at (200, 200), so its clock background is centered at (240, 240).
    constexpr int cellOrigin = 200;
    constexpr int tileCenter = cellOrigin + 40;
    constexpr int pitch = 100;
    assert(window.scene->isClockGridVisible());
    const auto regions = window.scene->clockRegions();
    assert(!regions.isEmpty() && regions.size() == size.x() * size.y());
    QHash<QPoint, int> background;
    for (const auto &region : regions) {
        assert((region.x - tileCenter) % pitch == 0 && (region.y - tileCenter) % pitch == 0);
        const QPoint tile((region.x - tileCenter) / pitch, (region.y - tileCenter) / pitch);
        assert(!background.contains(tile));
        background.insert(tile, region.phase);
    }
    assert(background == mapping->coordPhaseMap);
    for (int y = 0; y < size.y(); ++y) {
        for (int x = 0; x < size.x(); ++x) {
            const int phase = board.getCoorPos_Phase(x + crop.x(), y + crop.y()) - 1;
            assert(background.value(QPoint(x, y), -1) == phase);
        }
    }

    int cells = 0;
    for (const auto &layer : window.scene->fastCellsByLayer()) {
        for (const auto &cell : layer) {
            const QPoint tile((cell.x - cellOrigin) / pitch, (cell.y - cellOrigin) / pitch);
            assert(background.value(tile, -1) == cell.phase);
            ++cells;
        }
    }
    assert(cells > 0);
    // Exercise the scene's spatial index immediately after every remap,
    // including when several layouts arrive before the next paint event.
    const auto visible = window.scene->items(window.scene->fastRenderBounds(),
                                             Qt::IntersectsItemBoundingRect);
    for (auto *item : visible) assert(item->scene() == window.scene);
    assert(!window.view->viewport()->grab().isNull());
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-clock-background-test");
    checkManualPlacement();
    checkRoutedClockPalette();
    checkPhaseCodes();
    checkGridControls(false, false);
    checkGridControls(true, true);
    checkGridControls(true, false);
    checkManualTemplates();
    checkSchemePhaseUpdates();
    const auto source = dir.filePath("xor2.v");
    assert(argc == 5 && QFile::copy(QString::fromLocal8Bit(argv[1]), source));
    const QFileInfo bundled(QString::fromLocal8Bit(argv[1]));
    checkLogicPreview(QDir(bundled.dir().filePath("..")));
    const auto toy = layoutOutputBase(bundled);
    const auto maj = layoutOutputBase(QFileInfo(bundled.dir().filePath("../MAJ/xor2.v")));
    assert(toy.absolutePath().endsWith("/runs/TOY"));
    assert(maj.absolutePath().endsWith("/runs/MAJ"));
    assert(layoutOutputBase(QFileInfo(source)).absolutePath() == dir.path());
    MainWindow window;
    window.disableStartupRestore();
    window.show();
    auto *clockGrid = window.findChild<QAction *>("clockZones");
    assert(clockGrid && clockGrid->isCheckable());
    LayoutOptions options;
    options.method = LayoutMethod::Heuristic;
    options.gridBudgetSeconds = 3;
    options.generations = 12;
    options.population = 32;
    const auto check = [&](const QString &label, CLOCK_SCHEME scheme) {
        options.clockScheme = label;
        clockGrid->setChecked(false);
        assert(!window.scene->isClockGridVisible());
        runLayout(window, source, options);
        assert(clockGrid->isChecked());
        checkBackground(window, options, scheme);
        const auto path = window.currentFilePath();
        assert(path.startsWith(dir.path()) && path.endsWith(".ifcn"));
        window.scene->clearPhaseRecord();
        assert(window.scene->clockRegions().isEmpty());
        assert(window.mapIfcnFile(path, false));
        checkBackground(window, options, scheme);

        // Legacy files can name a fixed scheme without supplying phase tiles.
        // Reconstruct the entire grid, including any crop and pattern offset.
        QFile packed(path);
        assert(packed.open(QIODevice::ReadOnly));
        const auto contents = packed.readAll();
        const auto marker = contents.indexOf("#phase map");
        assert(marker > 0);
        assert(contents.contains("encoding=periodic_hex_2bit_row_major"));
        assert(contents.count("\ntile(") == 1 && contents.contains("\ntile(0,0):0x"));
        assert(window.findChild<GateLevelMapping *>()->clockPeriodSize() == 4);
        // Even a 3x5 crop must display the full period stored in the file.
        window.encodeClockPhasesAction->trigger();
        const auto code = singlePhaseCode(window.phaseCodecTable, 4);
        assert(contents.contains("\ntile(0,0):" + code.toLatin1() + ";"));
        window.phaseCodecCancelButton->click();
        QFile legacy(dir.filePath("legacy.ifcn"));
        assert(legacy.open(QIODevice::WriteOnly));
        assert(legacy.write(contents.left(marker)) == marker);
        legacy.close();
        clockGrid->setChecked(false);
        assert(window.mapIfcnFile(legacy.fileName(), false));
        assert(window.findChild<GateLevelMapping *>()->clockPeriodSize() == 0);
        assert(clockGrid->isChecked());
        checkBackground(window, options, scheme);
    };
    // Reusing a single scene catches stale clocks left by the previous scheme.
    check("USE", CLOCK_SCHEME::USE);
    check("2DDWave", CLOCK_SCHEME::TDD);
    check("RES", CLOCK_SCHEME::RES);
    check("USE", CLOCK_SCHEME::USE);
    options.automaticGrid = false;
    options.width = 3;
    options.height = 5;
    check("USE", CLOCK_SCHEME::USE);
    const auto checkResult = [&](const char *path, const QString &label, CLOCK_SCHEME scheme) {
        options.clockScheme = label;
        clockGrid->setChecked(false);
        assert(window.mapIfcnFile(QString::fromLocal8Bit(path), false));
        assert(clockGrid->isChecked());
        checkBackground(window, options, scheme, true);
    };
    checkResult(argv[2], "USE", CLOCK_SCHEME::USE);
    checkResult(argv[3], "RES", CLOCK_SCHEME::RES);
    checkResult(argv[4], "2DDWave", CLOCK_SCHEME::TDD);

    // Loading a malformed external file must preserve the active design,
    // including its physical cells, clock regions and gate-level metadata.
    auto *mapping = window.findChild<GateLevelMapping *>();
    assert(mapping);
    QFile original(QString::fromLocal8Bit(argv[4]));
    assert(original.open(QIODevice::ReadOnly));
    const QByteArray data = original.readAll();
    assert(data.contains(", and,"));
    const auto importVariant = [&](QByteArray bytes, const QString &fileName) {
        QFile variant(dir.filePath(fileName));
        assert(variant.open(QIODevice::WriteOnly));
        assert(variant.write(bytes) == bytes.size());
        variant.close();
        return window.mapIfcnFile(variant.fileName(), false);
    };
    const auto originalSites = window.scene->fastCellsByLayer().first().size();
    assert(originalSites > 0);
    assert(importVariant(QByteArray(data).replace(", and,", ", AND,"), "upper.ifcn"));
    assert(window.scene->fastCellsByLayer().first().size() == originalSites);
    const auto fileName = window.currentFilePath();
    const auto metadata = mapping->metadata;
    const auto routes = mapping->mappedRouteCells;
    const auto regions = window.scene->clockRegions().size();
    assert(!importVariant(QByteArray(data).replace(", and,", ", xnd,"), "invalid.ifcn"));
    assert(window.currentFilePath() == fileName && mapping->currentMappingFilePath == fileName);
    assert(mapping->metadata == metadata && mapping->mappedRouteCells == routes);
    assert(window.scene->fastCellsByLayer().first().size() == originalSites);
    assert(window.scene->clockRegions().size() == regions);
    checkBackground(window, options, CLOCK_SCHEME::TDD, true);
}
