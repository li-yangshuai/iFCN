#include "WorkspaceMenu.h"
#include "layout/VerilogHandler.h"
#include "power/EnergyRun.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/widgets/CircuitSchematicView.h"
#include <QTabWidget>
#include "ui/widgets/LayoutDialog.h"
#include "ui/widgets/WaveformData.h"
#include "ui/widgets/waveformwindow.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsSimpleTextItem>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QSvgRenderer>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <cassert>
#include <cmath>

namespace {
QByteArray contents(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read %s", qPrintable(path));
    return file.readAll();
}

template<typename T>
T *child(QObject *parent, const char *name)
{
    auto *item = parent->findChild<T *>(name);
    if (!item) qFatal("Missing control %s", name);
    return item;
}

template<typename Predicate>
void waitFor(const char *step, Predicate ready)
{
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (ready()) loop.quit();
    });
    poll.start(20);
    QTimer::singleShot(40000, &loop, &QEventLoop::quit);
    loop.exec();
    if (!ready()) qFatal("Timeout waiting for %s", step);
}

QAction *action(QMenu *menu, const QString &name)
{
    for (auto *item : menu->actions()) {
        if (item->text().remove('&') == name && item->isEnabled()) return item;
    }
    qFatal("Cannot trigger %s", qPrintable(name));
}

QMenu *editorMenu(MainWindow &editor, const QString &name)
{
    for (auto *menu : editor.findChildren<QMenu *>())
        if (menu->title().remove('&') == name) return menu;
    qFatal("Missing menu %s", qPrintable(name));
}

QString metric(const MainWindow &editor, const QString &label)
{
    auto *table = editor.layoutInfoTable;
    for (int i = 0; i < table->rowCount(); ++i)
        if (table->item(i, 0)->text() == label) return table->item(i, 1)->text();
    qFatal("Missing metric %s", qPrintable(label));
}

void runLayout(MainWindow &editor)
{
    const QString algorithm = LayoutMethods::title(LayoutMethod::Heuristic);
    auto *menu = child<QToolButton>(&editor, "primaryAlgorithmButton")->menu();
    bool mapped = false;
    QObject scope;
    QObject::connect(editor.layoutHandler(), &VerilogHandler::operationStarted, &scope, [&] {
        assert(editor.schematicTabs->isTabEnabled(0) && !editor.schematicTabs->isTabEnabled(1));
        assert(editor.schematicTabs->currentWidget() == editor.logicSchematicView);
    });
    QObject::connect(editor.layoutHandler(), &VerilogHandler::operationFinished, &scope, [&] { mapped = true; });
    QObject::connect(editor.layoutHandler(), &VerilogHandler::operationFailed, &scope,
                     [](const QString &message) { qFatal("GA failed: %s", qPrintable(message)); });
    QTimer::singleShot(0, &scope, [] {
        auto *dialog = qobject_cast<LayoutDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->selectedFile().isEmpty());
        assert(dialog->options().method == LayoutMethod::Heuristic);
        assert(dialog->options().clockScheme == "USE" && dialog->options().automaticGrid);
        auto *goal = child<QComboBox>(dialog, "gridGoal");
        goal->setCurrentIndex(goal->findData(true));
        child<QSpinBox>(dialog, "gridBudgetSeconds")->setValue(4);
        assert(dialog->options().firstFeasible);
        child<QPushButton>(dialog, "runLayout")->click();
    });
    action(menu, algorithm)->trigger();
    waitFor("GA placement and routing", [&] { return mapped; });
    assert(metric(editor, "Algorithm") == algorithm);
    assert(metric(editor, "Clock scheme") == "USE");
    assert(metric(editor, "Grid mode") == "Automatic");
}

void checkWaveform(const QString &path)
{
    WaveformData capture;
    QString error;
    if (!capture.load(path, &error)) qFatal("Waveform error: %s", qPrintable(error));
    assert(capture.samples >= 16 && capture.traces.size() == 7);
    using Kind = WaveformTrace::Kind;
    const auto trace = [&](const QString &name, Kind kind) -> const QVector<double> & {
        for (const auto &entry : capture.traces)
            if (entry.name == name && entry.kind == kind && entry.minimum < entry.maximum)
                return entry.values;
        qFatal("Missing or constant trace %s in %s", qPrintable(name), qPrintable(path));
    };
    const auto &a = trace("a", Kind::Input);
    const auto &b = trace("b", Kind::Input);
    const auto &y = trace("y", Kind::Output);
    for (int phase = 0; phase < 4; ++phase)
        trace(QStringLiteral("Clock %1").arg(phase), Kind::Clock);

    // Both paths in this USE layout traverse phases 0 -> 1 -> 2 -> 3 -> 0.
    // Compare each input with the following hold, skipping only the startup output.
    constexpr int cycles = 8;
    const auto hold = [&](int cycle) { return (2 * cycle + 1) * capture.samples / (2 * cycles); };
    for (int cycle = 0; cycle < cycles; ++cycle) {
        const int i = hold(cycle);
        const bool highA = cycle & 2, highB = cycle & 1;
        assert((highA ? a[i] : -a[i]) > 0.5 && (highB ? b[i] : -b[i]) > 0.5);
        if (cycle + 1 < cycles) {
            const double output = y[hold(cycle + 1)];
            assert((highA != highB ? output : -output) > 0.5);
        }
    }
    qInfo("XOR2 passed all four input combinations in %s (%d samples)", qPrintable(path), capture.samples);
}

void saveQca(MainWindow &editor, const QString &path, int cells)
{
    QTimer::singleShot(0, [path] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->acceptMode() == QFileDialog::AcceptSave);
        dialog->selectFile(path);
        static_cast<QDialog *>(dialog)->accept();
    });
    action(editorMenu(editor, "File"), "Save As…")->trigger();
    assert(editor.currentFilePath() == path && !editor.isWindowModified());
    const auto qca = contents(path);
    assert(qca.contains("[#TYPE:DESIGN]") && qca.count("[TYPE:QCADCell]") == cells);
}

void exportPreview(MainWindow &editor, const QString &png)
{
    // The canvas exports vector graphics. Rasterize the same artwork for the preview.
    const auto svg = png + ".svg";
    assert(editor.exportCellLevelLayout(svg));
    QSvgRenderer renderer(svg);
    assert(renderer.isValid() && !renderer.defaultSize().isEmpty());
    QImage image(renderer.defaultSize() * 2, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    assert(image.save(png));
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid() && argc == 2);
    const auto source = dir.filePath("xor2_demo.v");
    assert(QFile::copy(QString::fromLocal8Bit(argv[1]), source));
    const QString originalDir = QDir::currentPath();
    const QString exportDir = qEnvironmentVariable("IFCN_FLOW_EXPORT_DIR");
    assert(QDir::setCurrent(dir.path()));
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("TMPDIR", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qunsetenv("IFCN_ENERGY_MODE");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QTimer watcher;
    QObject::connect(&watcher, &QTimer::timeout, &app, [] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            qFatal("Unexpected dialog: %s", qPrintable(box->text()));
    });
    watcher.start(20);

    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    host.show();
    MainWindow *editor = host.openFileInNewTab(source);
    assert(editor && editor->verilogSourcePath() == source);
    assert(editor->verilogSourceContent().trimmed() == QString::fromUtf8(contents(source)).trimmed());
    runLayout(*editor);
    auto *views = editor->schematicTabs;
    assert(views->isTabEnabled(0) && views->isTabEnabled(1));
    assert(views->currentWidget() == editor->logicSchematicView);
    const auto logicFile = dir.filePath("logic.svg");
    const auto routedFile = dir.filePath("routed.svg");
    assert(editor->saveCircuitSchematicGraphic(logicFile));
    views->setCurrentIndex(1);
    assert(views->currentWidget() == editor->circuitSchematicView);
    assert(editor->saveCircuitSchematicGraphic(routedFile));
    assert(contents(logicFile).contains("<svg") && contents(routedFile).contains("<svg"));
    assert(contents(logicFile) != contents(routedFile));
    views->setCurrentIndex(0);
    const QString layout = editor->currentFilePath();
    const QFileInfo info(layout);
    assert(layout.startsWith(dir.path() + "/") && info.suffix() == "ifcn");
    const auto base = info.absoluteDir().filePath(info.completeBaseName());
    const auto mapped = contents(layout);
    assert(mapped.contains("#clock scheme: USE") && mapped.contains("#grid mode: Automatic"));
    const int cells = metric(*editor, "Current cells").toInt();
    assert(cells > 0);

    auto *simulation = editorMenu(*editor, "Simulation");
    auto *energy = editorMenu(*editor, "Energy Analysis");
    const auto menus = workspaceMenus(host.menuBar());
    assert(menus.contains(simulation->menuAction()));
    assert(menus.contains(energy->menuAction()));
    action(simulation, "Start Bistable Simulation")->trigger();
    WaveformWindow *viewer = nullptr;
    waitFor("bistable simulation", [&] {
        for (auto *widget : QApplication::topLevelWidgets())
            if (auto *window = qobject_cast<WaveformWindow *>(widget)) viewer = window;
        return viewer && viewer->isVisible();
    });
    assert(viewer->traceCount() == 7 && viewer->windowFilePath() == base + ".rst");
    auto *status = child<QLabel>(editor->customStatusBar, "latestStatusMessage");
    assert(QDir::fromNativeSeparators(status->toolTip()).contains(base + ".rst"));
    checkWaveform(base + ".rst");
    const auto bistable = contents(base + ".rst");
    viewer->close();

    // Older versions wrote snapshots here and overwrote a user's existing design.
    const QString existing = base + "_energy_input.qca";
    QFile sentinel(existing);
    assert(sentinel.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    assert(sentinel.write("preserve") == 8);
    sentinel.close();
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        assert(dialog);
        auto *mode = child<QComboBox>(dialog, "energyMode");
        mode->setCurrentIndex(mode->findData(int(EnergySettings::Mode::Balanced)));
        child<QDoubleSpinBox>(dialog, "energyPeriod")->setValue(5);
        child<QSpinBox>(dialog, "energyCycles")->setValue(8);
        child<QPushButton>(dialog, "runEnergy")->click();
    });
    action(energy, "Start Energy Analysis…")->trigger();
    QWidget *results = nullptr;
    waitFor("energy analysis", [&] {
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->objectName() == "energyResults") results = widget;
        return results && results->isVisible();
    });
    assert(QDir::fromNativeSeparators(status->toolTip()).contains(base + "_energy.txt"));
    checkWaveform(base + "_energy.rst");
    assert(contents(existing) == "preserve");
    assert(QDir(dir.path()).entryList({"ifcn_simulation_*.qca"}, QDir::Files).isEmpty());
    const auto report = contents(base + "_energy.txt");
    assert(report.contains("available=TRUE") && report.contains("cycle_count=7\n"));
    assert(report.contains("clock_period_s=5e-12") && report.contains("duration_s=4e-11"));
    assert(report.contains("time_step_s=1e-16") && report.contains("[PER_CYCLE]"));
    const int start = report.indexOf("[PER_CELL]");
    const int end = report.indexOf("[#PER_CELL]");
    assert(start >= 0 && end > start);
    assert(report.mid(start, end - start).count('\n') == cells + 2);
    assert(!QImage(base + "_energy_distribution.png").isNull());
    assert(child<QTableWidget>(results, "energyCyclesTable")->rowCount() == 7);
    const auto power = child<QLabel>(results, "estimatedBathPower")->text();
    bool ok = false;
    const double value = power.section(' ', 0, 0).toDouble(&ok);
    assert(power.endsWith(" nW") && ok && std::isfinite(value) && value > 0);
    qInfo("GA/USE mapped %d cells, estimated bath power %s", cells, qPrintable(power));
    assert(editor->currentFilePath() == layout && contents(layout) == mapped);
    assert(contents(base + ".rst") == bistable && metric(*editor, "Current cells").toInt() == cells);
    child<QPushButton>(results, "openEnergyWaveform")->click();
    auto *energyWave = results->findChild<WaveformWindow *>();
    auto *cycleChart = child<QWidget>(results, "energyCycleChart");
    assert(energyWave && !energyWave->isWindow() && energyWave->isVisible() && !cycleChart->isVisible());
    assert(energyWave->windowFilePath() == base + "_energy.rst" && energyWave->traceCount() > 0);
    child<QPushButton>(results, "openEnergyWaveform")->click();
    assert(!energyWave->isVisible() && cycleChart->isVisible());
    results->close();
    action(simulation, "Simulation Waveform")->trigger();
    assert(viewer->isVisible() && !results->isVisible());
    assert(viewer->windowTitle().contains(QFileInfo(base + ".rst").fileName()));
    viewer->close();
    action(energy, "Energy Results")->trigger();
    assert(results->isVisible() && !viewer->isVisible());
    results->close();
    const auto qca = base + ".qca";
    saveQca(*editor, qca, cells);

    // At low screen zoom the output label can be hidden until the export paint pass.
    const QRectF bounds = editor->scene->exportContentBounds();
    bool foundOutput = false;
    for (auto *item : editor->scene->items()) {
        auto *label = qgraphicsitem_cast<QGraphicsSimpleTextItem *>(item);
        if (label && label->text() == "y") {
            assert(bounds.contains(label->sceneBoundingRect()));
            foundOutput = true;
        }
    }
    assert(foundOutput);

    assert(QDir::setCurrent(originalDir));
    if (!exportDir.isEmpty()) {
        const QDir destination(exportDir);
        if (!destination.exists()) qFatal("Missing export directory %s", qPrintable(exportDir));
        const auto preview = dir.filePath("preview.png");
        exportPreview(*editor, preview);
        for (const auto &path : {source, layout, base + ".rst", qca, preview,
                                 base + "_energy.txt", base + "_energy.rst", base + "_energy_distribution.png"}) {
            const auto target = destination.filePath(QFileInfo(path).fileName());
            if (!QFile::copy(path, target)) qFatal("Cannot export %s", qPrintable(target));
        }
    }
    auto *mapping = editor->findChild<GateLevelMapping *>();
    assert(mapping && !mapping->nodes.isEmpty());
    editor->loadFile(qca, false);
    assert(mapping->nodes.isEmpty() && mapping->metadata.isEmpty());
    assert(!editor->scene->usesFastCells() && !editor->isWindowModified());
    int loaded = 0;
    for (const auto &layer : editor->layers) loaded += layer.size();
    assert(loaded == cells);
}
