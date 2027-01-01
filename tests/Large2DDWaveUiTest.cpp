#include "ui/mainwindow/MainWindow.h"
#include "ui/widgets/CircuitSchematicView.h"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QProgressDialog>
#include <QSpinBox>
#include <QMenu>
#include <QEventLoop>
#include <QFile>
#include <QGraphicsPathItem>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

namespace {
void require(bool condition, const char *message)
{
    if (!condition) qFatal("%s", message);
}

QString metric(const QTableWidget *table, const QString &name)
{
    for (int i = 0; i < table->rowCount(); ++i)
        if (table->item(i, 0) && table->item(i, 0)->text() == name && table->item(i, 1))
            return table->item(i, 1)->text();
    qFatal("Missing field: %s", qPrintable(name));
}

QByteArray contents(const QString &path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), qPrintable(path));
    return file.readAll();
}

void checkSchematicCrossing(const QTemporaryDir &dir)
{
    CircuitSchematicView view;
    view.setCircuit("crossing",
                    {{0, "a", "input", {0, 1}}, {1, "b", "input", {1, 0}},
                     {2, "x", "output", {2, 1}}, {3, "y", "output", {1, 2}}},
                    {{0, 2, {{0, 1}, {1, 1}, {2, 1}}}, {1, 3, {{1, 0}, {1, 1}, {1, 2}}}}, {});
    // Inspect a small region around the central crossing. The jump must
    // remain visible beside the vertical wire even with a clipped viewport.
    QImage image(128, 128, QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    view.scene()->render(&painter, image.rect(), QRectF(224, 160, 32, 32));
    painter.end();
    require(image.pixelColor(76, 50).lightness() < 100, "Missing visible crossing arc");
    require(view.exportToSvg(dir.filePath("crossing.svg")) && view.exportToPdf(dir.filePath("crossing.pdf")),
            "Cannot export the schematic with crossings");
}

void checkTiledSelection()
{
    QCADScene scene;
    scene.beginFastRenderBuild(1);
    scene.addFastCell(800, 0, 0, 0, CellType::InputCell, "a");
    scene.addFastCell(840, 0, 0, 0, CellType::NormalCell);
    for (int i = 0; i < 20000; ++i)
        scene.addFastCell(1000 + 20 * (i % 100), 20 * (i / 100), 0, 0, CellType::NormalCell);
    scene.finalizeFastRenderBuild();
    QCADView view;
    view.setScene(&scene);
    scene.setSceneRect(0, -600, 3200, 4800);
    view.setEmptyStateVisible(false);
    view.resize(640, 480);
    view.show();
    view.centerOn(800, 0);
    QApplication::processEvents();
    require(scene.items().isEmpty(), "Large layer allocated a graphics item for every cell");
    const auto drag = [&](QPoint from, QPoint to) {
        const auto send = [&](QEvent::Type type, QPoint point, Qt::MouseButton button, Qt::MouseButtons down) {
            const QPoint pos = view.mapFromScene(point);
            QMouseEvent event(type, pos, view.viewport()->mapToGlobal(pos), button, down, Qt::NoModifier);
            QApplication::sendEvent(view.viewport(), &event);
        };
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        if (to != from) send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    drag({800, 0}, {800, 0});
    require(scene.selectedItems().size() == 1 && scene.items().size() < 10,
            "A large layer must pick a cell without instantiating the entire layer");
    drag({800, 0}, {840, 0});
    require(scene.isFastCellOccupied(0, 800, 0), "Dragged a cell onto a non-interactive neighbor");
    drag({800, 0}, {840, 40});
    require(scene.isFastCellOccupied(0, 840, 40) && !scene.isFastCellOccupied(0, 800, 0),
            "A picked cell did not move its stored position");
    drag({780, -40}, {900, 80});
    require(scene.selectedItems().size() == 2, "Rubber band missed cells in a tiled layer");
    const auto before = scene.fastCellsByLayer().first();
    require(scene.addFastCell(920, 0, 0, 0, CellType::NormalCell), "Could not append a cell");
    scene.selectFastCells(0, before.size());
    require(scene.selectedItems().size() == 3, "Newly pasted cell cannot join a large layer selection");
    require(scene.undoFastInsertion(0, before) && scene.selectedItems().size() == 2,
            "Undo left a proxy for a removed cell");
    drag({720, 0}, {720, 0});
    require(scene.selectedItems().isEmpty() && scene.items().isEmpty(), "Unselected proxies were not retired");
}

void checkInvalidPreviews(MainWindow &window, const QTemporaryDir &dir, const QByteArray &valid)
{
    const auto active = window.currentFilePath();
    const auto *model = window.findChild<GateLevelMapping *>();
    const auto routeCount = model->routes.size();
    const auto reject = [&](const QByteArray &text) {
        QFile file(dir.filePath("incomplete.ifcn"));
        require(text != valid && file.open(QIODevice::WriteOnly) && file.write(text) == text.size(),
                "Cannot create incomplete layout");
        file.close();
        require(!window.mapIfcnFile(file.fileName(), false) && window.isGatePreview() &&
                window.currentFilePath() == active && model->routes.size() == routeCount,
                "Invalid gate preview replaced the active design");
    };
    const QByteArray crossing = R"(#algorithm: 2ddwave_lgd_large
#mapping mode: combinational
#cell count: 900000
#nodes info
0, a, input, (0,1);
1, b, input, (1,0);
2, x, output, (3,1);
3, y, output, (2,2);
#nodes info
#paths info
(0,2): (0,1),(1,1),(2,1),(3,1);
(1,3): (1,0),(1,1),(1,2),(2,2);
#paths info
)";
    const QByteArray packed = crossing + "#phase map\n#phase codec: phase_count=4, block_size=4, "
        "encoding=packed_hex_2bit_row_major\ntile(0,0):0xe4394e93;\n#phase map\n";
    const QByteArray expanded = crossing + "#phase map\n(0,1):1;(1,0):1;(1,1):2;(2,1):3;"
        "(3,1):0;(1,2):3;(2,2):0;\n#phase map\n";
    const auto shifted = "#phase origin: top-left=(1,0)\n" + crossing;
    const QByteArray absolute = R"(#absolute bbox: (8,8)-(9,9)
#algorithm: 2ddwave_lgd_large
#layout area: width: 2, height: 2, area: 4
#mapping mode: combinational
#nodes info
0, a, input, (8,8);
1, x, output, (9,9);
#nodes info
#paths info
(0,1): (8,8),(9,8),(9,9);
#paths info
)";
    const auto mixed = QByteArray(absolute).replace("width", "Width").replace("height", "Height");
    const auto passive = QByteArray(absolute).replace("x, output", "x, wire");
    const auto explicitSink = "#primary output nodes: 1\n" + QByteArray(passive).replace("wire", "fanout");
    for (const auto &legal : {packed, expanded, shifted, absolute, mixed, passive, explicitSink,
                              crossing + "#clock scheme consistency: success\n"}) {
        QFile file(dir.filePath("crossing.ifcn"));
        require(file.open(QIODevice::WriteOnly) && file.write(legal) == legal.size(), "Cannot write crossing");
        file.close();
        GateLevelMapping candidate;
        require(candidate.prepareFile(file.fileName()), "Rejected a legal straight crossing");
        if (legal == passive || legal == explicitSink)
            require(candidate.nodes.value(1).type == "output", "Preview lost a passive output terminal");
        if (legal == absolute || legal == mixed)
            require(candidate.coordPhaseMap.value(QPoint(9, 9), -1) == 2 &&
                    !candidate.coordPhaseMap.contains(QPoint(0, 0)),
                    "Legacy absolute coordinates lost their clock origin");
        if (legal == shifted)
            require(candidate.coordPhaseMap.value(QPoint(0, 1), -1) == 2,
                    "Legacy phase origin preceding the algorithm was lost");
        require(!candidate.metadata.contains("clock scheme consistency") &&
                candidate.metadata.contains("2ddwave template consistency") == legal.contains("#phase map"),
                "Clock status was copied from an unverified header");
    }
    reject(QByteArray(absolute).replace("area: 4", "area: 5"));
    reject(QByteArray(absolute).replace("(8,8)-", "(-8,8)-"));
    reject(QByteArray(absolute).replace("-(9,9)", "-(10,10)"));
    reject("#layout area: Width: 3, Height: 3, Area: 9\n" + crossing);
    reject("#layout area: width: 1, height: 1\n" + absolute);
    reject("#edges number: 3\n#edges number: 2\n" + crossing);
    reject("#layout area: width: 3, height: 3, area: 9\n" + crossing);
    reject(QByteArray(crossing).replace("b, input", "a, input"));
    reject(QByteArray(crossing).replace("x, output", "a, output"));
    reject(QByteArray(crossing).replace("x, output", "y, output"));
    reject(QByteArray(packed).replace("#algorithm:", "#Algorithm:").replace("e4394e93", "00000000"));
    reject("#algorithm: other\n" + packed);
    reject("#phase count: 4\n#phase count: 4\n" + packed);
    reject(crossing + "#physical phase trace: layer_aware_xyz\n"
                      "#physical phase map\n(0,5,0):1;\n#physical phase map\n");
    reject("#phase count: 3\n" + crossing);
    reject("#clock scheme: USE\n" + crossing);
    reject(packed + "#physical phase map\n(0,5,0):0;\n#physical phase map\n");
    reject(expanded + "#physical phase map\n(0,5,1):2;\n#physical phase map\n");
    const QByteArray tag = "#algorithm: 2ddwave_lgd_large\n";
    reject(expanded.mid(tag.size()) + tag);
    reject(QByteArray(expanded).replace("(1,2),(2,2)", "(2,1),(2,2)"));
    reject(QByteArray(packed).replace("e4394e93", "00000000"));
    reject(QByteArray(expanded).replace("(1,1):2;", "(1,1):3;"));
    reject(valid.left(valid.indexOf("#paths info")));
    reject(QByteArray(valid).remove(valid.lastIndexOf("#paths info"), int(sizeof("#paths info") - 1)));
    const int wire = valid.indexOf("\n(", valid.indexOf("#paths info")) + 1;
    reject(QByteArray(valid).remove(wire, valid.indexOf('\n', wire) - wire + 1));
    const int firstOutput = valid.indexOf("#primary output nodes: ") + int(sizeof("#primary output nodes: ") - 1);
    reject(QByteArray(valid).replace(firstOutput, valid.indexOf(',', firstOutput) - firstOutput, "987654"));
    const int clock = valid.indexOf("tile(0,0):0x") + int(sizeof("tile(0,0):0x") - 1);
    reject(QByteArray(valid).replace(clock, valid.indexOf(';', clock) - clock, "00000000"));
    reject(QByteArray(valid).replace(", and, (", ", maj, ("));

    const int count = valid.indexOf("#cell count: ") + int(sizeof("#cell count: ") - 1);
    const int length = valid.indexOf('\n', count) - count;
    const auto actual = valid.mid(count, length).trimmed();
    require(actual.toInt() > 100000, "Expected a large c432 layout");
    const auto understated = QByteArray(valid).replace(count, length, "1");
    QFile file(dir.filePath("understated.ifcn"));
    require(file.open(QIODevice::WriteOnly) && file.write(understated) == understated.size(),
            "Cannot write layout with incorrect cell count");
    file.close();
    qputenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", "100000");
    GateLevelMapping candidate;
    require(candidate.prepareFile(file.fileName()) &&
            candidate.metadata.value("cell count").toLatin1() == actual &&
            candidate.coordPhaseMap.size() <= candidate.nodes.size() + candidate.routes.size() * 3,
            "An understated header bypassed the physical cell limit");
    qputenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", "1");
}

void checkGatePreview(MainWindow &window)
{
    auto *view = window.view;
    const auto center = view->viewport()->rect().center();
    view->setCanvasScale(0.02, center);
    const auto original = view->transform().m11();
    require(original < 0.05, "Gate preview incorrectly uses the 5% minimum");
    const auto wheel = [&](int angle) {
        QWheelEvent event(center, view->viewport()->mapToGlobal(center), QPoint(), QPoint(0, angle),
                          Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
        QApplication::sendEvent(view->viewport(), &event);
    };
    wheel(120);
    require(view->transform().m11() > original, "Gate preview did not zoom in");
    wheel(-120);
    require(qFuzzyCompare(view->transform().m11(), original), "Cannot zoom back out in gate preview");

    // A compressed route has few vertices even if it spans many tiles.
    const auto *mapping = window.findChild<GateLevelMapping *>();
    auto *graph = window.findChild<CircuitSchematicView *>("routedSchematic");
    require(mapping && graph, "Missing gate preview model or schematic");
    auto edge = mapping->routes.cbegin();
    for (; edge != mapping->routes.cend(); ++edge)
        if (edge->size() >= 2 && edge->size() <= 5 &&
            (edge->last() - edge->first()).manhattanLength() > 10) break;
    require(edge != mapping->routes.cend(), "Missing compressed long wire");
    graph->edgeActivated(edge.key().first, edge.key().second);
    const auto centerOf = [](QPoint p) { return QPointF(p) * 100 + QPointF(240, 240); };
    const auto distance = (edge->last() - edge->first()).manhattanLength();
    int highlights = 0;
    for (auto *item : window.scene->items()) {
        auto *path = qgraphicsitem_cast<QGraphicsPathItem *>(item);
        if (!path || path->zValue() < 20000) continue;
        ++highlights;
        require(path->path().pointAtPercent(0) == centerOf(edge->first()) &&
                path->path().currentPosition() == centerOf(edge->last()) &&
                qAbs(path->path().length() - distance * 100) < 0.5, "Incomplete wire highlight");
    }
    require(highlights == 1, "Preview must trace one continuous wire");

    // If the menu opens, fail inside its event loop instead of hanging the test.
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, [] { qFatal("Clock editing menu opened in gate preview"); });
    guard.start(250);
    for (auto *button : {window.selectModeButton, window.dragModeButton}) {
        button->click();
        QMouseEvent press(QEvent::MouseButtonPress, center, view->viewport()->mapToGlobal(center),
                          Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QApplication::sendEvent(view->viewport(), &press);
    }
    guard.stop();
    require(window.scene->clockRegions().isEmpty() && !window.isWindowModified(),
            "Clock menu changed the read-only preview");
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    require(dir.isValid() && argc == 2, "Expected a writable directory and c432.v");
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", "500000");
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-large-layout-test");
    qputenv("IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT", "20000");
    checkSchematicCrossing(dir);
    checkTiledSelection();
    const auto source = dir.filePath("test c432.v");
    require(QFile::copy(QString::fromLocal8Bit(argv[1]), source), "Cannot copy input");
    MainWindow window;
    window.disableStartupRestore();
    window.show();
    auto *handler = window.layoutHandler();
    QEventLoop loop;
    QString error;
    int finished = 0, stages = 0;
    QObject::connect(handler, &VerilogHandler::operationProgress, &loop, [&] { ++stages; });
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
        ++finished;
        loop.quit();
    });
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [&](const QString &message) {
        error = message;
        loop.quit();
    });
    QTimer::singleShot(120000, &loop, [] { qFatal("Timed out waiting for Large"); });
    LayoutOptions options;
    options.method = LayoutMethod::Large2DDWave;
    auto *choices = window.findChild<QWidget *>("waveChoices");
    auto *goal = window.findChild<QComboBox *>("waveGoal");
    auto *device = window.findChild<QComboBox *>("waveDevice");
    auto *apply = window.findChild<QPushButton *>("applyWaveGoal");
    auto *comparison = window.findChild<QLabel *>("waveComparison");
    require(choices && choices->isHidden() && goal && device && apply && comparison, "Premature or missing choices");
    handler->runLayout(source, options);
    require(error.isEmpty(), qPrintable(error));
    require(finished == 0, "The optimizer blocked the UI thread");
    loop.exec();
    require(error.isEmpty(), qPrintable(error));
    require(finished == 1 && stages >= 3, "Missing Large progress or completion");

    const auto base = dir.filePath("test c432_large_2ddwave/test c432_large_2ddwave");
    const auto path = base + "_initial.ifcn";
    const auto fileData = contents(path);
    const auto report = QJsonDocument::fromJson(contents(base + "_initial_summary.json")).object();
    require(report["layout_legal"].toBool() && report["input_sync_ok"].toBool()
            && report["device"] == "cpu" && report["gpu_candidates"] == 0
            && report["objective"] == "initial" && report["checks"].toArray().size() >= 18,
            "Large must validate the final layout");
    require(window.currentFilePath() == path && !window.isGatePreview(), "Missing mapped circuit");
    auto *circuitViews = window.findChild<QTabWidget *>("circuitViews");
    require(circuitViews, "Missing logic and routing views");
    const bool hadLogic = circuitViews->isTabEnabled(0);
    const auto *table = window.layoutInfoTable;
    require(metric(table, "Algorithm") == "2DDWave-LGD Large" && metric(table, "Nodes") == "506"
            && metric(table, "Input sync") == "Aligned"
            && metric(table, "Critical path").toInt() == report["critical_path"].toInt()
            && metric(table, "Cross").toInt() > 0, "Incorrect Layout Info");
    for (const auto *label : {"Placement and routing", "Mapping and export", "Layout loading"})
        require(metric(table, label).endsWith(" s"), "Missing Large stage time");
    const auto cells = metric(table, "Current cells").toInt();
    require(cells > 0 && window.scene->usesFastCells(), "No cells drawn");

    require(!choices->isHidden() && goal->currentData() == "initial" && !apply->isEnabled()
            && goal->count() == 5 && goal->itemData(1) == "cross" && goal->itemData(2) == "area"
            && goal->itemData(3) == "balance" && goal->itemData(4) == "sa"
            && !QFile::exists(base + "_sa.ifcn") && !QFile::exists(base + "_area.ifcn")
            && !QFile::exists(base + "_cross.ifcn") && !QFile::exists(base + "_balance.ifcn"),
            "The first run should only build the initial layout");
    auto *menu = window.findChild<QMenu *>("waveMenu");
    auto *primary = window.findChild<QToolButton *>("primaryAlgorithmButton");
    auto *devices = window.findChild<QMenu *>("waveDeviceMenu");
    require(menu && primary && primary->menu()->actions().contains(menu->menuAction())
            && menu->actions().first()->isChecked() && devices && menu->actions().contains(devices->menuAction()),
            "No narrow-screen menu");
    auto *areaAction = menu->actions().at(goal->findData("area"));
    auto *saAction = menu->actions().at(goal->findData("sa"));
    require(areaAction->data() == "area" && saAction->data() == "sa"
            && saAction->text() == "High Quality (SA)", "Missing optimization menu entries");
    require(device->isHidden() && device->currentData() == "auto" && device->count() == 3
            && devices->actions().size() == 3 && devices->actions().first()->isChecked(),
            "The initial CPU preview must leave Auto selected for optimization");
    auto *slack = window.findChild<QSpinBox *>("waveAreaSlack");
    auto *limit = window.findChild<QLabel *>("waveAreaLimit");
    auto *budgets = window.findChild<QMenu *>("waveBudgetMenu");
    require(slack && limit && slack->isHidden() && limit->isHidden() &&
            slack->minimum() == 0 && slack->maximum() == 100 && budgets, "Missing area allowance controls");
    // Balanced must work directly from a preview, without first opening Area first.
    goal->setCurrentIndex(goal->findData("balance"));
    require(!device->isHidden(), "Missing optimization device selector");
    device->setCurrentIndex(device->findData("cpu"));
    require(devices->actions().at(1)->isChecked(), "CPU selection lost in the folded menu");
    require(slack->value() == 0 && !slack->isHidden() && !limit->isHidden()
            && !handler->waveReferenceArea(), "A new design must start at 0% without a stale reference");
    for (const QString mode : {"balance", "area", "cross", "sa"}) {
        if (mode == "sa") device->setCurrentIndex(device->findData("gpu"));
        goal->setCurrentIndex(goal->findData(mode));
        require(apply->isEnabled() && apply->text() == "Optimize", "Missing optimization option");
        require(device->isHidden() == (mode == "sa"), "SA must use CPU without a device selector");
        require(slack->isHidden() == (mode != "balance") && limit->isHidden() == slack->isHidden(),
                "Only balanced search should show an allowance");
        const auto last = window.currentFilePath();
        const auto previous = finished;
        apply->click();
        require(error.isEmpty() && finished == previous && !choices->isEnabled()
                && window.currentFilePath() == last, "Goal search must leave the canvas intact while running");
        loop.exec();
        require(error.isEmpty(), qPrintable(error));
        const auto stem = base + "_" + mode;
        const auto result = QJsonDocument::fromJson(contents(stem + "_summary.json")).object();
        require(circuitViews->isTabEnabled(0) == hadLogic && circuitViews->isTabEnabled(1),
                "Switch lost schematic");
        require(finished == previous + 1 && window.currentFilePath() == stem + ".ifcn"
                && goal->currentData() == mode && choices->isEnabled() && !apply->isEnabled()
                && result["requested_device"] == "cpu" && result["device"] == "cpu"
                && result["gpu_candidates"] == 0 && comparison->text().contains("CPU")
                && result["objective"] == mode && result["layout_legal"].toBool()
                && result["checks"].toArray().size() >= 18 && contents(path) == fileData
                && comparison->text().contains('%') && comparison->text().contains('\n')
                && comparison->text().contains(QString::number(report["area"].toInt()))
                && comparison->text().contains(QString::number(result["crossings"].toInt())),
                "Invalid optimized layout or comparison");
        if (mode == "area") require(result["area"].toInt() <= report["area"].toInt(), "Area got worse");
        if (mode == "cross") require(result["crossings"].toInt() <= report["crossings"].toInt(), "More crossings");
        if (mode == "sa") {
            require(device->currentData() == "gpu" && saAction->isChecked() && !saAction->isEnabled()
                    && comparison->text().contains("Three-stage SA") && !result.contains("area_slack_pct"),
                    "CPU-only SA changed the preferred device or used an area budget");
            device->setCurrentIndex(device->findData("cpu"));
            require(!apply->isEnabled() && saAction->isChecked() && !saAction->isEnabled(),
                    "Changing device invalidated the current SA layout");
        }
    }
    const auto area = QJsonDocument::fromJson(contents(base + "_area_summary.json")).object()["area"].toInt();
    const auto locked = QJsonDocument::fromJson(contents(base + "_balance_summary.json")).object();
    const auto original = contents(base + "_balance.ifcn");
    require(locked["reference_area"] == area && locked["area_cap"] == area
            && locked["area_slack_pct"].toInt(-1) == 0 && locked["area"].toInt() <= area,
            "Balanced must default to the Area first footprint");
    goal->setCurrentIndex(goal->findData("balance"));
    require(apply->text() == "Show" && limit->text().contains(QString::number(area)),
            "Cannot reopen locked balance");
    slack->setValue(5);
    require(apply->text() == "Optimize" && limit->text().contains(QString::number(area * 105 / 100)),
            "Changing the cap did not update the action or area limit");
    const auto beforeBudget = finished;
    apply->click();
    require(error.isEmpty() && finished == beforeBudget && !slack->isEnabled(),
            "The budget must stay fixed until the search finishes");
    loop.exec();
    require(error.isEmpty(), qPrintable(error));
    const auto relaxed = QJsonDocument::fromJson(contents(base + "_balance_5_summary.json")).object();
    require(relaxed["area_slack_pct"] == 5 && relaxed["reference_area"] == area
            && relaxed["area_cap"] == area * 105 / 100
            && relaxed["area"].toInt() <= relaxed["area_cap"].toInt()
            && relaxed["crossings"].toInt() <= locked["crossings"].toInt()
            && window.currentFilePath() == base + "_balance_5.ifcn" && slack->value() == 5
            && !apply->isEnabled() && comparison->text().contains("5%")
            && contents(base + "_balance.ifcn") == original && contents(path) == fileData,
            "A different allowance overwrote or reused the wrong result");
    // Keep Auto, CPU and GPU separate even when Auto uses the same physical device.
    const auto relaxedFile = contents(base + "_balance_5.ifcn");
    const bool testCuda = qEnvironmentVariableIntValue("IFCN_TEST_LARGE_GPU") == 1;
    for (const QString backend : {"auto", "gpu"}) {
        if (backend == "gpu" && !testCuda) continue;
        devices->actions().at(device->findData(backend))->trigger();
        require(device->currentData() == backend && apply->isEnabled() && apply->text() == "Optimize"
                && !handler->hasWaveLayout("balance", 5, backend), "Different device shared CPU cache");
        const auto before = finished;
        apply->click();
        require(error.isEmpty() && !device->isEnabled() && finished == before, "Device changed during search");
        loop.exec();
        require(error.isEmpty(), qPrintable(error));
        const auto prefix = base + "_balance_5_" + backend;
        const auto run = QJsonDocument::fromJson(contents(prefix + "_summary.json")).object();
        const int count = run["gpu_candidates"].toInt(-1);
        const auto actual = run["device"].toString();
        require(run["requested_device"] == backend && handler->waveDevice() == backend
                && handler->hasWaveLayout("balance", 5, backend)
                && window.currentFilePath() == prefix + ".ifcn" && !apply->isEnabled()
                && run["reference_area"] == area && handler->waveReferenceArea() == area
                && run["area"].toInt() <= area * 105 / 100
                && contents(base + "_balance_5.ifcn") == relaxedFile, "Device selection changed CPU reference");
        require((actual == "gpu" && count > 0 && comparison->text().contains("GPU")
                    && comparison->text().contains(QString::number(count))) ||
                (backend == "auto" && actual == "cpu" && count == 0 && comparison->text().contains("CPU")
                    && !handler->waveDeviceNote().isEmpty()), "Actual device or candidate count not displayed");
    }
    const auto loadCached = [&](auto activate) {
        const int progressBeforeSwitch = stages;
        const int previous = finished;
        activate();
        if (error.isEmpty() && finished == previous) loop.exec();
        require(error.isEmpty(), qPrintable(error));
        require(finished == previous + 1 && stages == progressBeforeSwitch,
                "Saved layout was recomputed or did not finish loading");
    };
    device->setCurrentIndex(device->findData("cpu"));
    require(apply->isEnabled() && apply->text() == "Show", "Missing CPU cache after switching devices");
    loadCached([&] { apply->click(); });
    require(window.currentFilePath() == base + "_balance_5.ifcn", "Wrong cached CPU result");
    auto *keepArea = budgets->actions().first();
    require(keepArea->isEnabled() && budgets->menuAction()->isEnabled(), "Cannot change an active budget");
    loadCached([&] { keepArea->trigger(); });
    require(keepArea->isChecked() && !keepArea->isEnabled() && slack->value() == 0
            && window.currentFilePath() == base + "_balance.ifcn", "Menu failed to restore locked layout");
    slack->setValue(5);
    require(apply->text() == "Show" && apply->isEnabled(), "Missing cached 5% result");
    loadCached([&] { apply->click(); });
    require(window.currentFilePath() == base + "_balance_5.ifcn", "Wrong cached budget result");
    handler->selectWaveGoal("balance", -1);
    handler->selectWaveGoal("balance", 101);
    handler->selectWaveGoal("area", 5);
    handler->selectWaveGoal("sa", 5);
    handler->selectWaveGoal("area", 0, "unknown");
    require(choices->isEnabled() && handler->waveAreaSlack() == 5 && error.isEmpty(),
            "Invalid allowance reached the backend");
    for (const QString mode : {"initial", "sa", "area", "initial"}) {
        goal->setCurrentIndex(goal->findData(mode));
        require(apply->isEnabled() && apply->text() == "Show", "Expected a saved layout");
        loadCached([&] {
            if (mode == "area") areaAction->trigger();
            else if (mode == "sa") saAction->trigger();
            else apply->click();
        });
        require(window.currentFilePath() == base + "_" + mode + ".ifcn", "Wrong cached goal");
    }
    require(metric(table, "Current cells").toInt() == cells, "Initial layout was lost");
    // Explicit GPU cannot silently reuse CPU results when CUDA is unavailable.
    const auto cudaVisibility = qgetenv("CUDA_VISIBLE_DEVICES");
    qputenv("CUDA_VISIBLE_DEVICES", "-1");
    devices->actions().at(device->findData("gpu"))->trigger();
    areaAction->trigger();
    if (error.isEmpty()) loop.exec();
    if (cudaVisibility.isNull()) qunsetenv("CUDA_VISIBLE_DEVICES");
    else qputenv("CUDA_VISIBLE_DEVICES", cudaVisibility);
    require(!error.isEmpty() && window.currentFilePath() == path
            && !QFile::exists(base + "_area_gpu.ifcn") && !handler->hasWaveLayout("area", 0, "gpu"),
            "Unavailable GPU silently used the CPU");
    error.clear();
    devices->actions().at(device->findData("cpu"))->trigger();
    const auto backup = source + ".backup";
    require(QFile::rename(source, backup), "Cannot move input");
    areaAction->trigger();
    require(!error.isEmpty() && window.currentFilePath() == path && menu->actions()[0]->isChecked()
            && !areaAction->isChecked(), "Changed source reopened stale layout or checked wrong goal");
    require(QFile::rename(backup, source), "Cannot restore input");
    error.clear();
    const auto cached = base + "_area.ifcn";
    QFile replaced(cached);
    require(replaced.open(QIODevice::WriteOnly) && replaced.write(fileData) == fileData.size(),
            "Cannot substitute cached result");
    replaced.close();
    goal->setCurrentIndex(goal->findData("area"));
    apply->click();
    if (error.isEmpty()) loop.exec();
    require(!error.isEmpty() && window.currentFilePath() == path && !areaAction->isChecked()
            && !handler->hasWaveLayout("area", 0, "cpu") && apply->text() == "Optimize",
            "Changed cache replaced the active layout or cannot be rebuilt");
    error.clear();
    // Exercise the multi-million-cell display path without allocating such a layout.
    qputenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", "1");
    qputenv("IFCN_MAX_INTERACTIVE_LAYOUT_AREA", "1");
    const auto rebuild = [&](const QString &mode, const QString &label, const QString &target) {
        const int previous = finished;
        const int previousStages = stages;
        goal->setCurrentIndex(goal->findData(mode));
        require(apply->text() == label && apply->isEnabled() && !handler->hasWaveLayout(mode, 0, "cpu"),
                "Missing cache offered as a saved result");
        apply->click();
        if (error.isEmpty() && finished == previous) loop.exec();
        require(error.isEmpty(), qPrintable(error));
        require(finished == previous + 1 && stages > previousStages && window.currentFilePath() == target
                && handler->hasWaveLayout(mode, 0, "cpu") && handler->hasWaveLayout("cross", 0, "cpu")
                && handler->hasWaveLayout("balance", 5, "cpu"), "Rebuild lost the session or failed");
    };
    rebuild("area", "Optimize", cached);
    loadCached([&] { handler->selectWaveGoal("initial", 0, "cpu"); });
    require(QFile::remove(cached) && contents(path) == fileData, "Cannot remove cached area layout");
    rebuild("area", "Optimize", cached);
    require(QFile::remove(path), "Cannot remove initial layout");
    rebuild("initial", "Rebuild", path);
    require(handler->hasWaveLayout("area", 0, "cpu"), "Rebuilding initial layout lost the area result");
    const auto rebuiltInitial = contents(path);
    loadCached([&] { handler->selectWaveGoal("cross", 0, "cpu"); });
    require(window.isGatePreview(), "The cached goal must follow the interactive cell limit");
    checkGatePreview(window);
    checkInvalidPreviews(window, dir, rebuiltInitial);
    require(!choices->isHidden() && handler->hasWaveLayout("initial", 0, "cpu"),
            "Preview navigation discarded the optimization session");
    // Manual opens of large files keep servicing UI timers. A nested open
    // cannot replace the document while a candidate is being prepared.
    QFile padded(dir.filePath("large-manual.ifcn"));
    const QByteArray padding(8 * 1024 * 1024, ' ');
    require(padded.open(QIODevice::WriteOnly) && padded.write(rebuiltInitial) == rebuiltInitial.size()
            && padded.write(padding) == padding.size(), "Cannot create a large layout");
    padded.close();
    bool loading = false;
    QTimer::singleShot(0, &window, [&] {
        loading = window.findChild<QProgressDialog *>("layoutLoadProgress") != nullptr
                  && !window.mapIfcnFile(path, false);
    });
    require(window.loadFile(padded.fileName(), false) && loading && window.isGatePreview()
            && window.currentFilePath() == padded.fileName(), "Manual IFCN open blocked the event loop");
    require(choices->isHidden() && !primary->menu()->actions().contains(menu->menuAction()), "A separate file load retained old optimization controls");
    require(!window.exportCellLevelLayout(dir.filePath("empty.svg")), "Exported a preview as QCA cells");
    require(!window.toolBox->isEnabled(), "An overview must not accept cell edits");
    const auto *gates = window.findChild<QToolButton *>("previewGates");
    const auto *automatic = window.findChild<QToolButton *>("previewAuto");
    require(gates && automatic && gates->isChecked() && !automatic->isEnabled(),
            "Cell preview cannot be selected without interactive cells");
    const auto *mapping = window.findChild<GateLevelMapping *>();
    require(mapping && mapping->clockPeriodSize() == 4
            && mapping->coordPhaseMap.size() <= mapping->nodes.size() + mapping->routes.size() * 3,
            "A periodic gate preview must not expand all wire clocks");
    window.refreshLayoutInfoPanel();
    require(metric(table, "Current cells") == "Gate preview"
            && !window.scene->usesFastCells() && !window.scene->itemsBoundingRect().isEmpty(),
            "Empty or mislabeled gate preview");
    window.centerViewOnItems();
    window.view->viewport()->grab();
    qunsetenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS");
    qunsetenv("IFCN_MAX_INTERACTIVE_LAYOUT_AREA");
    require(window.mapIfcnFile(path, false) && !window.isGatePreview()
            && window.toolBox->isEnabled()
            && automatic->isEnabled() && automatic->isChecked()
            && metric(table, "Current cells").toInt() == cells, "Stale gate preview");

    // A failed rerun must never reopen a stale success report or overwrite its output.
    const int beforeFailure = finished;
    QFile bad(source);
    require(bad.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot replace input");
    bad.write("invalid verilog");
    bad.close();
    handler->runLayout(source, options);
    if (error.isEmpty()) loop.exec();
    require(!error.isEmpty() && finished == beforeFailure && contents(path) == rebuiltInitial
            && metric(table, "Current cells").toInt() == cells, "Failed run replaced the layout");
}
