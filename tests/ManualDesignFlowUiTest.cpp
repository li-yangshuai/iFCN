#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/view/QCADScene.h"
#include "ui/widgets/WaveformData.h"
#include "ui/widgets/waveformwindow.h"

#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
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
    for (auto *action : host.menuBar()->actions()) {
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

void place(QCADScene *scene, int column, CellType type, QString label = {})
{
    scene->setEditMode(EditMode::Insert);
    scene->setCurrentClockIndex(column / 2);
    scene->setItemType(type);
    QGraphicsSceneMouseEvent click(QEvent::GraphicsSceneMousePress);
    click.setButton(Qt::LeftButton);
    click.setButtons(Qt::LeftButton);
    click.setScenePos(QPointF(column * 20 + 10, 10));
    QApplication::sendEvent(scene, &click);
    assert(click.isAccepted());
    if (label.isEmpty()) return;

    for (auto *item : scene->items()) {
        auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        if (!cell || cell->myCellType != type) continue;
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
    TabbedMainWindow host;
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

    place(scene, 0, CellType::InputCell, "A");
    expected = "output cell";
    run->trigger();
    waitFor("missing output warning", [&] { return expected.isEmpty() && noSnapshot(); });
    assert(!waveAction->isEnabled() && !energyAction->isEnabled());
    assert(root.entryList({"*.rst"}, QDir::Files).isEmpty());

    for (int i = 1; i < 7; ++i) place(scene, i, CellType::NormalCell);
    place(scene, 7, CellType::OutputCell, "Y");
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
    const auto readWave = [](const QString &path) {
        QFile file(path);
        assert(file.open(QIODevice::ReadOnly));
        return file.readAll();
    };
    QByteArray reference = readWave(wave);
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
            reference = readWave(path);
        } else {
            assert(readWave(path) == reference);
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

    // Only save the design after both analyses to exercise the unsaved path.
    const auto qca = root.filePath("wire.qca");
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        dialog->selectFile(qca);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    command(*editor, "Ctrl+S")->trigger();
    assert(!editor->isWindowModified() && editor->currentFilePath() == qca);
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
    vectors.write("A\n1\n0\n1\n0\n");
    vectors.close();
    auto *vectorsAction = command(*reopened, "Ctrl+F");
    assert(reopenedSim->actions().contains(vectorsAction));
    vectorsAction->trigger();
    Typewindow *table = nullptr;
    for (auto *widget : QApplication::topLevelWidgets())
        if (auto *window = qobject_cast<Typewindow *>(widget)) table = window;
    assert(table);
    auto *vectorTable = table->findChild<QTableView *>();
    auto *add = table->findChild<QAction *>("vectorInsertAfter");
    auto *before = table->findChild<QAction *>("vectorInsertBefore");
    auto *remove = table->findChild<QAction *>("vectorDelete");
    assert(vectorTable && vectorTable->isVisible() && add && before && remove);
    assert(add->isEnabled() && !before->isEnabled() && !remove->isEnabled());
    add->trigger();
    assert(vectorTable->model()->columnCount() == 3);
    vectorTable->setCurrentIndex(vectorTable->model()->index(0, 2));
    assert(before->isEnabled() && remove->isEnabled());
    remove->trigger();
    assert(vectorTable->model()->columnCount() == 2 && !remove->isEnabled());
    assert(QMetaObject::invokeMethod(table, "loadDataFromFile", Q_ARG(QString, vectors.fileName())));
    const auto *model = table->findChild<QTableView *>()->model();
    assert(model->rowCount() == 1 && model->columnCount() == 6);
    assert(model->index(0, 0).data().toString() == "A");
    table->close();
    auto *selective = command(*reopened, "Ctrl+G");
    assert(reopenedSim->actions().contains(selective));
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
    assert(stimulus.name == "A" && stimulus.values[800] > 0.5 && stimulus.values[4000] < -0.5);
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
    assert(selectiveWave.load(savedWave) && selectiveWave.traces.front().values[800] > 0.5);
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
    reopened->loadFile(broken.fileName(), false);
    assert(reopened->isWindowModified() && reopened->currentFilePath() == qca);
    assert(last->text() == "Simulation Waveform" && reopened->layers.size() == 2);
    reopened->loadFile(qca);
    assert(reopened->layers.size() == 1 && reopened->layers.first().size() == 8);
    assert(!last->isEnabled() && last->text() == "Simulation Waveform");
    assert(reopened->findChild<QMenu *>("showSimulationResultsHistory")->isEmpty());
    assert(!reopened->isWindowModified());
}
