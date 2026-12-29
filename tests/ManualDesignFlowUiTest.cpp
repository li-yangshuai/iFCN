#include "WorkspaceMenu.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/view/QCADScene.h"
#include "ui/widgets/WaveformData.h"
#include "ui/widgets/typewindow.h"
#include "ui/widgets/waveformwindow.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QGraphicsSceneMouseEvent>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>
#include <cmath>

namespace {
QAction *command(MainWindow &editor, const char *shortcut)
{
    for (auto *action : editor.findChildren<QAction *>())
        if (action->shortcut() == QKeySequence(shortcut) && action->isEnabled()) return action;
    qFatal("Missing action %s", shortcut);
}

QMenu *topMenu(TabbedMainWindow &host, const char *name, const char *title)
{
    for (auto *action : workspaceMenus(host.menuBar())) {
        auto *menu = action->menu();
        if (menu && menu->objectName() == name) {
            assert(menu->title() == title);
            return menu;
        }
    }
    qFatal("Missing top-level menu %s", name);
}

QAction *menuAction(QMenu *menu, const char *title)
{
    for (auto *action : menu->actions())
        if (action->text().remove('&') == title) return action;
    qFatal("Missing action %s in %s", title, qPrintable(menu->title()));
}

Typewindow *visibleVectorEditor()
{
    Typewindow *editor = nullptr;
    for (auto *widget : QApplication::topLevelWidgets()) {
        auto *window = qobject_cast<Typewindow *>(widget);
        if (!window || !window->isVisible()) continue;
        assert(!editor);
        editor = window;
    }
    assert(editor);
    return editor;
}

template<class Predicate>
void waitFor(const char *step, Predicate ready)
{
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (ready()) loop.quit();
    });
    poll.start(20);
    QTimer::singleShot(45000, &loop, &QEventLoop::quit);
    loop.exec();
    if (!ready()) qFatal("Timeout waiting for %s", step);
}

void place(QCADScene *scene, QPoint grid, int phase, CellType type, QString label = {})
{
    scene->setEditMode(EditMode::Insert);
    scene->setCurrentClockIndex(phase);
    scene->setItemType(type);
    const QPointF site(grid.x() * 20, grid.y() * 20);
    QGraphicsSceneMouseEvent click(QEvent::GraphicsSceneMousePress);
    click.setButton(Qt::LeftButton);
    click.setButtons(Qt::LeftButton);
    click.setScenePos(site + QPointF(10, 10));
    QApplication::sendEvent(scene, &click);
    assert(click.isAccepted());
    if (label.isEmpty()) return;

    for (auto *item : scene->items()) {
        auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        if (!cell || cell->myCellType != type || cell->pos() != site) continue;
        QTimer::singleShot(0, [label] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            assert(dialog);
            dialog->setTextValue(label);
            dialog->accept();
        });
        QGraphicsSceneMouseEvent edit(QEvent::GraphicsSceneMouseDoubleClick);
        edit.setButton(Qt::LeftButton);
        scene->sendEvent(cell, &edit);
        assert(simon::name(*cell) == label.toStdString());
        return;
    }
    qFatal("Cell was not inserted");
}

QString singleFile(const QDir &dir, const QString &pattern)
{
    const auto files = dir.entryList({pattern}, QDir::Files);
    if (files.size() != 1) qFatal("Expected one %s in %s", qPrintable(pattern), qPrintable(dir.path()));
    return dir.filePath(files.first());
}

void checkWire(const QString &file)
{
    WaveformData data;
    QString error;
    if (!data.load(file, &error)) qFatal("%s", qPrintable(error));
    assert(data.samples == 12800 && data.traces.size() == 6);
    const auto &input = data.traces[0];
    const auto &output = data.traces[1];
    assert(input.name == "A" && input.kind == WaveformTrace::Kind::Input);
    assert(output.name == "Y" && output.kind == WaveformTrace::Kind::Output);
    // A wire spanning four clock zones forwards each bit one period later.
    for (int i = 0; i < 3; ++i) {
        const int sample = data.samples / 16 + i * data.samples / 4;
        const int sign = (i % 2 == 0) ? -1 : 1;
        assert(input.values[sample] * sign > 0.5);
        assert(output.values[sample + data.samples / 4] * sign > 0.5);
    }
    qInfo("Manual wire propagated 0, 1, 0 with one cycle of latency (%d samples)", data.samples);
}

void saveNewLayout(MainWindow &editor, const QString &path)
{
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        dialog->selectFile(path);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    command(editor, "Ctrl+S")->trigger();
    assert(!editor.isWindowModified() && editor.currentFilePath() == path);
}

void checkFixedCharges(const QString &path, CellType fixed)
{
    // Check the file itself. The legacy reader can recover a broken all-zero export.
    QFile file(path);
    assert(file.open(QIODevice::ReadOnly));
    const auto contents = file.readAll();
    const int start = contents.indexOf("cell_function=QCAD_CELL_FIXED");
    const int end = contents.indexOf("[#TYPE:QCADCell]", start);
    assert(start >= 0 && end > start);
    const auto block = contents.mid(start, end - start);
    const bool high = fixed == CellType::FixedCell_1;
    assert(block.contains(high ? "psz=1.00" : "psz=-1.00"));
    int dot = 0;
    for (const auto &line : block.split('\n')) {
        if (!line.startsWith("charge=")) continue;
        bool ok = false;
        const double charge = line.mid(7).toDouble(&ok);
        const bool charged = (dot++ % 2 == 0) == high;
        assert(ok && std::abs(charge / simon::constants::QCHARGE - int(charged)) < 1e-12);
    }
    assert(dot == 4);
}

void checkFixedGate(const QDir &root, CellType fixed)
{
    MainWindow gate;
    gate.disableStartupRestore();
    gate.show();
    auto *scene = gate.scene;
    // A nine-cell majority gate on Clock 0. The top arm selects AND or OR.
    place(scene, {2, 4}, 0, CellType::InputCell, "a");
    place(scene, {0, 2}, 0, CellType::InputCell, "b");
    place(scene, {4, 2}, 0, CellType::OutputCell, "c");
    place(scene, {2, 0}, 0, fixed);
    for (int i = 1; i <= 3; ++i) place(scene, {i, 2}, 0, CellType::NormalCell);
    for (int i : {1, 3}) place(scene, {2, i}, 0, CellType::NormalCell);
    assert(gate.layers.first().size() == 9 && gate.isWindowModified());

    command(gate, "Ctrl+H")->trigger();
    auto *vectors = visibleVectorEditor();
    vectors->findChild<QAction *>("vectorCombinations")->trigger();
    vectors->findChild<QPushButton *>("vectorRun")->click();
    waitFor("unsaved fixed gate", [&] {
        auto *viewer = gate.findChild<WaveformWindow *>();
        return viewer && viewer->isVisible();
    });
    WaveformData data;
    const auto waveform = gate.findChild<WaveformWindow *>()->windowFilePath();
    assert(data.load(waveform));
    assert(data.samples == 3005 && data.traces.size() == 7);
    assert(data.traces[0].name == "a" && data.traces[1].name == "b");
    assert(data.traces[2].name == "c" && data.traces[3].name == "Clock 0");
    const auto &a = data.traces[0].values;
    const auto &b = data.traces[1].values;
    const auto &output = data.traces[2].values;
    const auto &clock = data.traces[3];
    const bool isAnd = fixed == CellType::FixedCell_0;
    // At the reported cursor position, 01 must produce 0 for AND and 1 for OR.
    assert(a[1001] < 0 && b[1001] > 0);
    assert(isAnd ? output[1001] < -0.5 : output[1001] > 0.5);
    // Check all four input combinations during hold, allowing relaxed cells near zero.
    bool seen[4] = {};
    for (int i = 0; i < data.samples; ++i) {
        if (clock.values[i] != clock.minimum) continue;
        const bool inputA = a[i] > 0, inputB = b[i] > 0;
        seen[2 * inputA + inputB] = true;
        const bool high = isAnd ? inputA && inputB : inputA || inputB;
        assert(high ? output[i] > 0.5 : output[i] < -0.5);
    }
    for (bool checked : seen) assert(checked);

    const QString name = isAnd ? "AND" : "OR";
    const auto file = root.filePath(name + ".qca");
    saveNewLayout(gate, file);
    checkFixedCharges(file, fixed);
    const auto exportDir = qEnvironmentVariable("IFCN_FLOW_EXPORT_DIR");
    if (!exportDir.isEmpty()) {
        assert(QFile::copy(file, QDir(exportDir).filePath(name + ".qca")));
        assert(QFile::copy(waveform, QDir(exportDir).filePath(name + ".rst")));
    }

    // Mapped layouts keep only a cell type and may have no text label.
    MainWindow mapped;
    mapped.disableStartupRestore();
    mapped.scene->beginFastRenderBuild(1);
    assert(mapped.scene->addFastCell(0, 0, 0, 0, fixed));
    mapped.scene->finalizeFastRenderBuild();
    mapped.setDirty(true);
    const auto fastFile = root.filePath(name + "-mapped.qca");
    saveNewLayout(mapped, fastFile);
    checkFixedCharges(fastFile, fixed);
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    QDir root(dir.path());
    qputenv("TMPDIR", dir.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qunsetenv("IFCN_ENERGY_MODE");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    auto *editor = host.findChild<MainWindow *>();
    assert(editor);
    editor->disableStartupRestore();
    host.show();
    QApplication::processEvents();
    auto *scene = editor->scene;
    auto *simMenu = topMenu(host, "simulationMenu", "&Simulation");
    auto *energyMenu = topMenu(host, "energyMenu", "E&nergy Analysis");
    auto *run = menuAction(simMenu, "Start Bistable Simulation");
    auto *runEnergy = menuAction(energyMenu, "Start Energy Analysis…");
    assert(run == command(*editor, "Ctrl+B") && runEnergy == command(*editor, "Ctrl+E"));
    assert(!simMenu->actions().contains(runEnergy) && !energyMenu->actions().contains(run));
    auto *waveAction = menuAction(simMenu, "Simulation Waveform");
    auto *energyAction = menuAction(energyMenu, "Energy Results");
    assert(waveAction->objectName() == "showSimulationResults" && !waveAction->isEnabled());
    assert(energyAction->objectName() == "showEnergyResults" && !energyAction->isEnabled());
    auto *toolbar = editor->findChild<QToolBar *>("workspaceToolBar");
    assert(toolbar && !toolbar->findChild<QToolButton *>("analysisButton"));
    for (auto *item : {run, runEnergy, waveAction, energyAction})
        assert(!toolbar->actions().contains(item) && !toolbar->widgetForAction(item));
    const QString original = editor->currentFilePath();
    QString expected;
    QTimer warnings;
    QObject::connect(&warnings, &QTimer::timeout, [&] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box) return;
        if (expected.isEmpty() || !box->text().contains(expected, Qt::CaseInsensitive))
            qFatal("Unexpected dialog: %s", qPrintable(box->text()));
        expected.clear();
        box->accept();
    });
    warnings.start(10);
    const auto noSnapshot = [&] { return root.entryList({"ifcn_simulation_*.qca"}, QDir::Files).isEmpty(); };
    expected = "Place QCA cells";
    run->trigger();
    assert(expected.isEmpty() && noSnapshot());

    place(scene, {0, 0}, 0, CellType::InputCell, "A");
    expected = "output cell";
    run->trigger();
    waitFor("missing output warning", [&] { return expected.isEmpty() && noSnapshot(); });
    assert(!waveAction->isEnabled() && !energyAction->isEnabled());
    assert(root.entryList({"*.rst"}, QDir::Files).isEmpty());

    for (int i = 1; i < 7; ++i) place(scene, {i, 0}, i / 2, CellType::NormalCell);
    place(scene, {7, 0}, 3, CellType::OutputCell, "Y");
    const auto unchanged = [&] {
        assert(editor->isWindowModified() && editor->currentFilePath() == original);
        int cells = 0;
        for (auto *item : scene->items()) if (item->type() == QCADCellItem::Type) ++cells;
        assert(cells == 8 && noSnapshot());
    };
    unchanged();
    run->trigger();
    assert(!run->isEnabled() && !runEnergy->isEnabled());
    WaveformWindow *viewer = nullptr;
    waitFor("unsaved simulation", [&] {
        for (auto *widget : QApplication::topLevelWidgets())
            if (auto *window = qobject_cast<WaveformWindow *>(widget)) viewer = window;
        return viewer && viewer->isVisible() && noSnapshot();
    });
    assert(viewer->traceCount() == 6);
    const auto wave = singleFile(root, "*.rst");
    auto *status = editor->customStatusBar->findChild<QLabel *>("latestStatusMessage");
    // The rendered line may be elided on small screens. Its tooltip retains the full path.
    assert(status && QDir::fromNativeSeparators(status->toolTip()).contains(wave));
    assert(viewer->windowFilePath() == wave);
    checkWire(wave);
    viewer->close();
    assert(waveAction->isEnabled() && !energyAction->isEnabled());
    assert(menuAction(simMenu, "Run Again")->isEnabled());
    waveAction->trigger();
    assert(viewer->isVisible() && viewer->isWindow());
    viewer->showMinimized();
    waveAction->trigger();
    assert(viewer->isVisible() && !viewer->isMinimized());
    viewer->close();
    unchanged();

    // Launch the next engine as soon as its predecessor displays the result.
    // The accelerated versions must generate identical waveforms.
    const auto readFile = [](const QString &path) {
        QFile file(path);
        assert(file.open(QIODevice::ReadOnly));
        return file.readAll();
    };
    QByteArray reference = readFile(wave);
    for (const auto *shortcut : {"Ctrl+Alt+B", "Ctrl+Shift+C", "Ctrl+Alt+C"}) {
        const auto oldFiles = root.entryList({"*.rst"}, QDir::Files);
        viewer = nullptr;
        auto *engine = command(*editor, shortcut);
        assert(simMenu->actions().contains(engine));
        engine->trigger();
        waitFor(shortcut, [&] {
            for (auto *widget : QApplication::topLevelWidgets()) {
                if (auto *window = qobject_cast<WaveformWindow *>(widget))
                    if (window->isVisible()) viewer = window;
            }
            return viewer && noSnapshot();
        });
        auto added = root.entryList({"*.rst"}, QDir::Files);
        for (const auto &name : oldFiles) added.removeAll(name);
        assert(added.size() == 1 && viewer->traceCount() == 6);
        const auto path = root.filePath(added.first());
        assert(QDir::fromNativeSeparators(status->toolTip()).contains(path));
        if (QByteArray(shortcut) == "Ctrl+Shift+C") {
            WaveformData coherence;
            assert(coherence.load(path) && coherence.traces[1].minimum < -0.5 &&
                   coherence.traces[1].maximum > 0.5);
            reference = readFile(path);
        } else {
            assert(readFile(path) == reference);
        }
        viewer->close();
        unchanged();
    }

    auto *history = editor->findChild<QMenu *>("showSimulationResultsHistory");
    assert(history && simMenu->actions().contains(history->menuAction()) && history->actions().size() == 3);
    assert(menuAction(simMenu, "Open Waveform…")->isEnabled());
    history->actions().last()->trigger();
    for (auto *window : editor->findChildren<WaveformWindow *>())
        if (window->isVisible()) {
            assert(window != viewer && window->traceCount() == 6);
            window->close();
        }
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        assert(dialog && !qobject_cast<QFileDialog *>(dialog));
        auto *mode = dialog->findChild<QComboBox *>("energyMode");
        assert(mode);
        mode->setCurrentIndex(mode->findData(int(EnergySettings::Mode::Balanced)));
        dialog->findChild<QDoubleSpinBox *>("energyPeriod")->setValue(5);
        dialog->findChild<QSpinBox *>("energyCycles")->setValue(8);
        dialog->findChild<QPushButton *>("runEnergy")->click();
    });
    runEnergy->trigger();
    QWidget *results = nullptr;
    waitFor("unsaved energy analysis", [&] {
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->objectName() == "energyResults" && widget->isVisible()) results = widget;
        return results && noSnapshot();
    });
    unchanged();
    const auto report = singleFile(root, "*_energy.txt");
    assert(QDir::fromNativeSeparators(status->toolTip()).contains(report));
    QFile file(report);
    assert(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    assert(bytes.contains("available=TRUE") && bytes.contains("cycle_count=7\n"));
    const auto energyWave = singleFile(root, "*_energy.rst");
    WaveformData data;
    assert(data.load(energyWave) && data.traces.size() == 6 && data.samples > 0);
    const auto heatmap = singleFile(root, "*_energy_distribution.png");
    assert(!QImage(heatmap).isNull());
    const auto power = results->findChild<QLabel *>("estimatedBathPower")->text();
    const double value = power.section(' ', 0, 0).toDouble();
    assert(std::isfinite(value) && value > 0);
    qInfo("Manual wire, 8 cells, estimated bath power %s", qPrintable(power));
    results->close();
    assert(waveAction->isEnabled() && energyAction->isEnabled());
    assert(menuAction(energyMenu, "Run Again")->isEnabled());
    auto *energyHistory = editor->findChild<QMenu *>("showEnergyResultsHistory");
    assert(energyHistory && energyMenu->actions().contains(energyHistory->menuAction()));
    assert(energyHistory->actions().size() == 1);
    energyAction->trigger();
    assert(results->isVisible() && !viewer->isVisible());
    assert(results->findChild<QLabel *>("estimatedBathPower")->text() == power);
    results->close();
    waveAction->trigger();
    assert(viewer->isVisible() && !results->isVisible());
    viewer->close();
    unchanged();

    // A selective run with no vectors should open an editable draft. Neither
    // the hand-drawn layout nor the 1, 0 stimulus needs a file on disk.
    auto *coherence = command(*editor, "Ctrl+H");
    assert(simMenu->actions().contains(coherence));
    coherence->trigger();
    auto *draft = visibleVectorEditor();
    auto *engine = draft->findChild<QComboBox *>("vectorEngine");
    auto *start = draft->findChild<QPushButton *>("vectorRun");
    auto *bits = draft->findChild<QTableView *>();
    auto *append = draft->findChild<QAction *>("vectorInsertAfter");
    assert(engine && engine->currentIndex() == 1 && start && start->isEnabled());
    assert(bits && bits->isVisible() && append && noSnapshot());
    auto *draftModel = bits->model();
    assert(draftModel->rowCount() == 1 && draftModel->columnCount() == 3);
    assert(draftModel->index(0, 2).data().toString() == "0");
    append->trigger();
    assert(draftModel->columnCount() == 4);
    assert(draftModel->setData(draftModel->index(0, 2), QStringLiteral("1"), Qt::EditRole));
    start->click();
    assert(!coherence->isEnabled() && !start->isEnabled());
    viewer = nullptr;
    waitFor("selective coherence with unsaved vectors", [&] {
        for (auto *window : editor->findChildren<WaveformWindow *>())
            if (window->isVisible()) viewer = window;
        return viewer && noSnapshot() && coherence->isEnabled();
    });
    WaveformData draftWave;
    assert(draftWave.load(viewer->windowFilePath()) && draftWave.traces.size() == 6);
    const auto &draftInput = draftWave.traces.first();
    assert(draftInput.name == "A" && draftInput.values[draftWave.samples / 4] > 0.5
           && draftInput.values[3 * draftWave.samples / 4] < -0.5);
    assert(start->isEnabled() && root.entryList({"*.vt"}, QDir::Files).isEmpty());
    viewer->close();
    // Change only temperature, then repeat the same unsaved sequence.
    // The input waveform must be identical while the output polarization changes.
    auto *settings = menuAction(simMenu, "Simulation Settings…");
    auto *options = draft->findChild<QPushButton *>("vectorSettings");
    assert(settings && options);
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->objectName() == "simulationSettingsDialog");
        auto *temperature = dialog->findChild<QDoubleSpinBox *>("coherenceTemperature");
        assert(temperature && temperature->value() == 1);
        assert(dialog->findChild<QDoubleSpinBox *>("coherenceRelaxation")->value() == 1);
        temperature->setValue(50);
        dialog->findChild<QSpinBox *>("bistableSamples")->setValue(4096);
        dialog->findChild<QSpinBox *>("bistableIterations")->setValue(80);
        dialog->findChild<QDoubleSpinBox *>("bistableTolerance")->setValue(0.0001);
        dialog->findChild<QPushButton *>("applySettings")->click();
    });
    options->click();
    start->click();
    assert(!settings->isEnabled() && !options->isEnabled());
    viewer = nullptr;
    waitFor("warmer coherence run", [&] {
        for (auto *window : editor->findChildren<WaveformWindow *>())
            if (window->isVisible()) viewer = window;
        return viewer && noSnapshot() && settings->isEnabled();
    });
    WaveformData warmer;
    assert(warmer.load(viewer->windowFilePath()) && warmer.traces.size() == 6);
    assert(warmer.traces.first().values == draftInput.values);
    assert(warmer.traces[1].values != draftWave.traces[1].values);
    qInfo("Coherence wire: peak output at 1 K = %.6g, at 50 K = %.6g",
          draftWave.traces[1].maximum, warmer.traces[1].maximum);
    viewer->close();
    engine->setCurrentIndex(0);
    start->click();
    viewer = nullptr;
    waitFor("custom bistable sample count", [&] {
        for (auto *window : editor->findChildren<WaveformWindow *>())
            if (window->isVisible()) viewer = window;
        return viewer && noSnapshot() && settings->isEnabled();
    });
    WaveformData custom;
    assert(custom.load(viewer->windowFilePath()) && custom.samples == 4096);
    viewer->close();
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        auto *iterations = dialog->findChild<QSpinBox *>("bistableIterations");
        auto *tolerance = dialog->findChild<QDoubleSpinBox *>("bistableTolerance");
        assert(iterations->value() == 80 && tolerance->value() == 0.0001);
        dialog->findChild<QPushButton *>("simulationRestoreDefaults")->click();
        assert(iterations->value() == 100 && tolerance->value() == 0.001);
        assert(dialog->findChild<QSpinBox *>("bistableSamples")->value() == 12800);
        assert(dialog->findChild<QDoubleSpinBox *>("coherenceTemperature")->value() == 1);
        dialog->accept();
    });
    settings->trigger();
    draft->close();
    unchanged();

    // Only save the design after both analyses to exercise the unsaved path.
    const auto qca = root.filePath("wire.qca");
    saveNewLayout(*editor, qca);
    assert(waveAction->isEnabled() && energyAction->isEnabled());
    auto *waveWarning = viewer->findChild<QLabel *>("analysisWarning");
    auto *energyWarning = results->findChild<QLabel *>("analysisWarning");
    assert(waveWarning && waveWarning->isHidden() && energyWarning && energyWarning->isHidden());
    QFile saved(qca);
    assert(saved.open(QIODevice::ReadOnly) && saved.readAll().count("[TYPE:QCADCell]") == 8);
    const QString exportDir = qEnvironmentVariable("IFCN_FLOW_EXPORT_DIR");
    if (!exportDir.isEmpty()) {
        const QDir out(exportDir);
        assert(QFile::copy(qca, out.filePath("wire.qca")));
        assert(QFile::copy(wave, out.filePath("wire.rst")));
        assert(QFile::copy(energyWave, out.filePath("wire_energy.rst")));
        assert(QFile::copy(report, out.filePath("wire_energy.txt")));
        assert(QFile::copy(heatmap, out.filePath("wire_energy_distribution.png")));
        QImage image(1280, 280, QImage::Format_ARGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        scene->render(&painter, {}, scene->itemsBoundingRect().adjusted(-10, -10, 10, 10));
        painter.end();
        assert(image.save(out.filePath("preview.png")));
    }

    // Reload the saved wire, force a failed waveform publication, and retry
    // via the vector editor. Only the successful retry may open a viewer.
    editor->slotAddLayer();
    waveAction->trigger();
    energyAction->trigger();
    assert(waveWarning->isVisible() && energyWarning->isVisible());
    viewer->close();
    results->close();
    auto *reopened = host.openFileInNewTab(qca);
    assert(reopened && !reopened->isWindowModified());
    auto *reopenedSim = topMenu(host, "simulationMenu", "&Simulation");
    auto *reopenedEnergy = topMenu(host, "energyMenu", "E&nergy Analysis");
    assert(reopenedSim != simMenu && reopenedEnergy != energyMenu);
    auto *last = menuAction(reopenedSim, "Simulation Waveform");
    assert(!last->isEnabled() && !menuAction(reopenedEnergy, "Energy Results")->isEnabled());
    const auto savedWave = root.filePath("wire.rst");
    assert(root.mkdir("wire.rst"));
    expected = "Cannot write";
    menuAction(reopenedSim, "Start Bistable Simulation")->trigger();
    waitFor("waveform write error", [&] { return expected.isEmpty() && noSnapshot(); });
    assert(QFileInfo(savedWave).isDir() && root.rmdir("wire.rst"));
    for (auto *widget : QApplication::topLevelWidgets())
        assert(!widget->isVisible() || !qobject_cast<WaveformWindow *>(widget));

    QFile vectors(root.filePath("wire.vt"));
    assert(vectors.open(QIODevice::WriteOnly));
    const QByteArray originalVectors = "A\n1\n0\n1\n0\n";
    assert(vectors.write(originalVectors) == originalVectors.size());
    vectors.close();
    auto *vectorsAction = command(*reopened, "Ctrl+F");
    auto *selective = command(*reopened, "Ctrl+G");
    assert(reopenedSim->actions().contains(vectorsAction) && reopenedSim->actions().contains(selective));
    selective->trigger();
    auto *table = visibleVectorEditor();
    auto *bistable = table->findChild<QComboBox *>("vectorEngine");
    assert(bistable && bistable->currentIndex() == 0);
    auto *vectorTable = table->findChild<QTableView *>();
    auto *add = table->findChild<QAction *>("vectorInsertAfter");
    auto *before = table->findChild<QAction *>("vectorInsertBefore");
    auto *remove = table->findChild<QAction *>("vectorDelete");
    assert(vectorTable && vectorTable->isVisible() && add && before && remove);
    // A new tab with the same input name must not inherit the first draft.
    auto *model = vectorTable->model();
    assert(model->columnCount() == 3 && model->index(0, 2).data().toString() == "0");
    assert(QMetaObject::invokeMethod(table, "loadDataFromFile", Q_ARG(QString, vectors.fileName())));
    model = vectorTable->model();
    assert(model->rowCount() == 1 && model->columnCount() == 6);
    assert(model->index(0, 0).data().toString() == "A");
    vectorTable->setCurrentIndex(model->index(0, 2));
    assert(add->isEnabled() && before->isEnabled() && remove->isEnabled());
    add->trigger();
    assert(model->columnCount() == 7 && model->index(0, 3).data().toString() == "0");
    vectorTable->setCurrentIndex(model->index(0, 3));
    remove->trigger();
    assert(model->columnCount() == 6 && model->index(0, 4).data().toString() == "1");
    // Change the third input from 1 to 0 without overwriting the source .vt.
    assert(model->setData(model->index(0, 4), QStringLiteral("0"), Qt::EditRole));
    table->close();
    vectorsAction->trigger();
    table = visibleVectorEditor();
    model = table->findChild<QTableView *>()->model();
    assert(model->columnCount() == 6 && model->index(0, 4).data().toString() == "0");
    table->close();
    selective->trigger();
    reopened->slotAddLayer(); // Edit during computation, before publishing the first result.
    viewer = nullptr;
    waitFor("selective simulation", [&] {
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->isVisible())
                if (auto *window = qobject_cast<WaveformWindow *>(widget)) viewer = window;
        return viewer && noSnapshot();
    });
    WaveformData selectiveWave;
    assert(selectiveWave.load(savedWave) && selectiveWave.samples == 12800);
    const auto &stimulus = selectiveWave.traces.front();
    assert(stimulus.name == "A" && stimulus.values[800] > 0.5 && stimulus.values[4000] < -0.5
           && stimulus.values[7200] < -0.5 && stimulus.values[10400] < -0.5);
    assert(readFile(vectors.fileName()) == originalVectors);
    assert(viewer->findChild<QLabel *>("analysisWarning")->isVisible());
    auto *rerun = viewer->findChild<QAction *>("rerunAnalysis");
    assert(rerun && rerun->isEnabled());
    viewer->close();
    auto *runAgain = menuAction(reopenedSim, "Run Again");
    assert(runAgain->isEnabled());
    runAgain->trigger();
    assert(!runAgain->isEnabled() && !rerun->isEnabled());
    viewer = nullptr;
    waitFor("rerun with current layout", [&] {
        for (auto *window : reopened->findChildren<WaveformWindow *>())
            if (window->isVisible()) viewer = window;
        return viewer && noSnapshot();
    });
    assert(viewer->findChild<QLabel *>("analysisWarning")->isHidden());
    assert(selectiveWave.load(savedWave) && selectiveWave.traces.front().values[800] > 0.5
           && selectiveWave.traces.front().values[7200] < -0.5);
    assert(readFile(vectors.fileName()) == originalVectors);
    viewer->close();
    // A failed retry must leave the last successful waveform available.
    assert(last->isEnabled() && QFile::rename(savedWave, root.filePath("previous.rst")));
    assert(root.mkdir("wire.rst"));
    expected = "Cannot write";
    viewer->findChild<QAction *>("rerunAnalysis")->trigger();
    waitFor("failed retry", [&] { return expected.isEmpty() && noSnapshot(); });
    last->trigger();
    assert(viewer->isVisible() && viewer->traceCount() == 6);
    viewer->close();
    QFile broken(root.filePath("broken.qca"));
    assert(broken.open(QIODevice::WriteOnly));
    broken.write("invalid design");
    broken.close();
    assert(!reopened->loadFile(broken.fileName(), false));
    const auto wire = readFile(qca);
    assert(broken.open(QIODevice::WriteOnly));
    assert(broken.write(wire.left(wire.size() / 2)) == wire.size() / 2);
    broken.close();
    assert(!reopened->loadFile(broken.fileName(), false));
    auto *pages = qobject_cast<QStackedWidget *>(host.centralWidget());
    assert(pages && pages->currentWidget() == reopened);
    const int pageCount = pages->count();
    assert(!host.openFileInNewTab(broken.fileName()));
    assert(pages->count() == pageCount && pages->currentWidget() == reopened);
    assert(reopened->isWindowModified() && reopened->currentFilePath() == qca);
    assert(last->isEnabled() && last->text() == "Simulation Waveform" && reopened->layers.size() == 2);
    assert(reopened->loadFile(qca));
    assert(reopened->layers.size() == 1 && reopened->layers.first().size() == 8);
    assert(!last->isEnabled() && last->text() == "Simulation Waveform");
    assert(reopened->findChild<QMenu *>("showSimulationResultsHistory")->isEmpty());
    assert(!reopened->isWindowModified());
    // Reloading a layout clears its results, but must not discard an unsaved draft.
    selective->trigger();
    auto *retained = visibleVectorEditor();
    assert(retained == table && retained->isWindowModified() && retained->needsReview());
    assert(retained->findChild<QTableView *>()->model()->index(0, 4).data().toString() == "0");
    assert(noSnapshot());
    retained->close();

    // An imported physical design can have non-grid centers, asymmetric dots
    // and nonzero initial conditions, including on non-fixed cells.
    auto physicalBytes = wire;
    auto setField = [&](int record, const QByteArray &key, const QByteArray &value) {
        const auto start = physicalBytes.indexOf("\n" + key + "=", record);
        const auto end = physicalBytes.indexOf('\n', start + 1);
        assert(record >= 0 && start > record && end > start);
        physicalBytes.replace(start + 1, end - start - 1, key + "=" + value);
    };
    const int cell = physicalBytes.indexOf("[TYPE:QCADCell]");
    setField(cell, "x", "0.125");
    setField(cell, "cell_options.cxCell", "17.625");
    setField(cell, "cell_options.dot_diameter", "4.25");
    const int dot = physicalBytes.indexOf("[TYPE:CELL_DOT]", cell);
    setField(dot, "x", "4.812500125");
    setField(dot, "diameter", "4.625");
    setField(dot, "charge", "1.25e-20");
    setField(dot, "spin", "0.125");
    setField(dot, "potential", "-0.03125");
    QFile physical(root.filePath("physical.qca"));
    assert(physical.open(QIODevice::WriteOnly) && physical.write(physicalBytes) == physicalBytes.size());
    physical.close();
    auto *geometry = host.openFileInNewTab(physical.fileName());
    assert(geometry);
    geometry->slotAddLayer();
    command(*geometry, "Ctrl+Z")->trigger();
    assert(geometry->layers.size() == 1 && !geometry->isWindowModified());
    // Redo the layer edit so the normal Save action is available again.
    auto *redo = geometry->findChild<QAction *>("editRedo");
    assert(redo && redo->isEnabled());
    redo->trigger();
    assert(geometry->layers.size() == 2 && geometry->isWindowModified());
    command(*geometry, "Ctrl+S")->trigger();
    assert(geometry->loadFile(physical.fileName(), false));
    assert(geometry->layers.size() == 2);
    auto *first = qgraphicsitem_cast<QCADCellItem *>(geometry->layers.first().first());
    assert(first && first->pos().x() == 0.125 && first->width == 17.625 && first->dot_diameter == 4.25);
    const auto &savedDot = first->dots[0];
    assert(std::abs(first->pos().x() + savedDot.x - 4.812500125) < 1e-14);
    assert(savedDot.diameter == 4.625 && std::abs(savedDot.charge / 1.25e-20 - 1.0) < 1e-14);
    assert(savedDot.spin == 0.125 && savedDot.potential == -0.03125);
    first->setSelected(true);
    command(*geometry, "Ctrl+C")->trigger();
    command(*geometry, "Ctrl+V")->trigger();
    auto *copy = qgraphicsitem_cast<QCADCellItem *>(geometry->layers.first().last());
    assert(copy && copy != first && copy->pos() == first->pos() + QPointF(20, 20));
    assert(copy->dots[0].x == savedDot.x && copy->dots[0].charge == savedDot.charge);
    // Closing an editor with selected cells used to invoke the selection
    // handler after the mapping object had been freed.
    assert(copy->isSelected());
    checkFixedGate(root, CellType::FixedCell_0);
    checkFixedGate(root, CellType::FixedCell_1);
    assert(noSnapshot());
}
