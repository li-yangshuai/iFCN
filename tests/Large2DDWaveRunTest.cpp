// Linux integration coverage for symlink inputs, old reports and process trees.
#include "layout/LayoutPaths.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QTabBar>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <sys/stat.h>

namespace {
void require(bool ok, const char *message)
{
    if (!ok) qFatal("%s", message);
}

void writeFile(const QString &name, const QByteArray &text)
{
    QFile f(name);
    require(f.open(QIODevice::WriteOnly) && f.write(text) == text.size(), "Cannot create test input");
}

QByteArray readFile(const QString &name)
{
    QFile f(name);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void run(MainWindow &window, const QString &input, bool success)
{
    auto *handler = window.layoutHandler();
    QEventLoop loop;
    bool finished = false;
    QString error;
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
        finished = true;
        loop.quit();
    });
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [&](const QString &message) {
        error = message;
        loop.quit();
    });
    LayoutOptions options;
    options.method = LayoutMethod::Large2DDWave;
    handler->runLayout(input, options);
    if (!finished && error.isEmpty()) loop.exec();
    require(success == finished && success == error.isEmpty(), qPrintable("Unexpected run status " + error));
}

void checkGeneratedTabClose(const QTemporaryDir &dir, const QString &benchmark)
{
    const auto source = dir.filePath("RCA2.v");
    require(QFile::copy(benchmark, source), "Cannot copy RCA2 input");
    TabbedMainWindow host(TabbedMainWindow::InitialPage::Home);
    host.show();
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    require(tabs && tabs->count() == 1, "Missing Start tab");
    auto *home = tabs->tabData(0).value<QMainWindow *>();
    QPointer<MainWindow> editor = host.openFileInNewTab(source);
    require(editor, "Cannot open RCA2 source tab");
    run(*editor, source, true);
    QApplication::processEvents();
    const auto layout = editor->currentFilePath();
    const auto report = dir.filePath("RCA2_large_2ddwave/RCA2_large_2ddwave_initial_summary.json");
    const auto bytes = readFile(layout), summary = readFile(report);
    require(!editor->isGatePreview() && !bytes.isEmpty() && !summary.isEmpty(), "Missing mapped RCA2 result");
    bool canSave = false;
    for (auto *action : editor->verilogSourceEditor->actions())
        if (action->shortcuts().contains(QKeySequence(QKeySequence::Save))) canSave = action->isEnabled();
    require(canSave, "Cannot save an unedited mapping as QCA");

    const int index = tabs->currentIndex();
    auto *button = tabs->tabButton(index, QTabBar::RightSide);
    if (!button) button = tabs->tabButton(index, QTabBar::LeftSide);
    auto *close = qobject_cast<QAbstractButton *>(button);
    require(close && close->isVisible() && close->isEnabled(), "Missing RCA2 tab close button");
    // Record and cancel close prompts so unexpected ones cannot hang the test.
    int prompts = 0;
    QTimer guard;
    QObject::connect(&guard, &QTimer::timeout, [&] {
        if (auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            require(dialog->parentWidget() == &host && dialog->isVisible() &&
                    dialog->windowModality() == Qt::WindowModal && dialog->button(QMessageBox::Cancel),
                    "Close confirmation is not attached to the tab host");
            ++prompts;
            dialog->button(QMessageBox::Cancel)->click();
        }
    });
    guard.start(10);
    require(!editor->isWindowModified(), "A published result was treated as an edit");
    close->click();
    QApplication::processEvents();
    guard.stop();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    require(!prompts && !editor && tabs->count() == 1 && home && home->isVisible(),
            "Closing an unedited mapping did not return directly to Start");
    require(readFile(layout) == bytes && readFile(report) == summary, "Closing changed the published result");
    editor = host.openFileInNewTab(layout);
    require(editor && editor->isVisible() && editor->isEnabled() && !editor->isWindowModified() &&
            tabs->count() == 2 && !QApplication::activeModalWidget(), "Cannot reopen the closed layout");

    // A real edit still needs confirmation. Cancel must leave the editor
    // usable, and undoing back to the loaded layout must clear the prompt.
    guard.start(10);
    const auto layers = editor->layers.size();
    editor->slotAddLayer();
    require(!editor->close() && prompts == 1 && editor->isWindowModified() &&
            editor->layers.size() == layers + 1 && !QApplication::activeModalWidget(),
            "Cancel did not preserve the edited mapping");
    require(QMetaObject::invokeMethod(editor, "slotUndo") && !editor->isWindowModified() &&
            editor->layers.size() == layers, "Undo did not restore the IFCN baseline");
    QMetaObject::invokeMethod(tabs, "tabCloseRequested", Q_ARG(int, tabs->currentIndex()));
    guard.stop();
    require(prompts == 1 && tabs->count() == 1 && home->isVisible(), "Undo left a spurious close prompt");
}

void checkSourceSaveAs(const QTemporaryDir &dir, const QString &source)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.show();
    editor.setVerilogSourceContent(QString::fromUtf8(readFile(source)), source);
    run(editor, source, true);
    const auto destination = dir.filePath("copy.v");
    auto *handler = editor.layoutHandler();
    for (bool accept : {false, true}) {
        editor.verilogSourceDock->show();
        editor.verilogSourceEditor->setFocus();
        QApplication::processEvents();
        QTimer::singleShot(10, [=] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            require(dialog, "Missing Verilog save dialog");
            if (!accept) return dialog->reject();
            auto *name = dialog->findChild<QLineEdit *>("fileNameEdit");
            require(name, "Missing file name editor");
            name->setText(destination);
            QMetaObject::invokeMethod(dialog, "accept");
        });
        bool saved = false;
        require(QMetaObject::invokeMethod(&editor, "slotSaveAs", Q_RETURN_ARG(bool, saved))
                && saved == accept && editor.verilogSourcePath() == (accept ? destination : source),
                "Save As did not preserve or change the source as requested");
        require(accept ? handler->waveGoal().isEmpty() : handler->waveGoal() == "initial",
                "Save As retained goals for another source or lost them on cancel");
    }
    require(readFile(destination) == readFile(source), "Save As changed the source text");
    run(editor, destination, true);
    require(editor.currentFilePath() == dir.filePath("copy_large_2ddwave/copy_large_2ddwave_initial.ifcn"),
            "The new source still uses the old output directory");
}

void checkReadOnlySources(const QTemporaryDir &dir)
{
    MainWindow editor;
    editor.disableStartupRestore();
    const auto data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/runs/";
    QString first;
    for (const auto &name : {QStringLiteral("project-a"), QStringLiteral("project-b")}) {
        QDir project(dir.filePath(name));
        require(project.mkpath("."), "Cannot create source directory");
        const auto input = project.filePath("top.v");
        writeFile(input, "module top(input a,output y); assign y=a; endmodule\n");
        const auto path = QFile::encodeName(project.path());
        require(::chmod(path.constData(), 0555) == 0, "Cannot mark source directory read-only");
        if (!QFileInfo(project.path()).isWritable()) { // Root can still write here.
            run(editor, input, true);
            const auto current = editor.currentFilePath();
            require(current.startsWith(data) && !readFile(current).isEmpty() && current != first
                    && !project.exists("top_large_2ddwave"), "Read-only inputs shared or lost their output");
            first = current;
            const auto cwd = QDir::currentPath();
            require(QDir::setCurrent(project.path()), "Cannot exercise a read-only working directory");
            QDir draft("verilog_source_source_generate");
            require(ensureLayoutDirectory(draft, QFileInfo()) && draft.absolutePath().startsWith(data),
                    "An untitled draft requires a writable working directory");
            require(QDir::setCurrent(cwd), "Cannot restore working directory");
        }
        require(::chmod(path.constData(), 0755) == 0, "Cannot clean up source directory");
    }
}

void simultaneousRuns(MainWindow &first, const QString &source, const QDir &results)
{
    MainWindow second;
    second.disableStartupRestore();
    const auto priorRuns = results.entryList({".large-ui-*"}, QDir::Dirs | QDir::Hidden);
    QEventLoop loop;
    int completed = 0;
    LayoutOptions options;
    options.method = LayoutMethod::Large2DDWave;
    for (auto *window : {&first, &second}) {
        auto *handler = window->layoutHandler();
        QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
            if (++completed == 2) loop.quit();
        });
        QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [](const QString &error) {
            qFatal("Concurrent layout failed: %s", qPrintable(error));
        });
        handler->runLayout(source, options);
    }
    // Delay both completion callbacks until the two Linux subprocesses
    // have published to the same destination. Only one public report survives.
    QElapsedTimer timer;
    timer.start();
    while (true) {
        int published = 0;
        for (const auto &name : results.entryList({".large-ui-*"}, QDir::Dirs | QDir::Hidden))
            published += !priorRuns.contains(name) && QDir(results.filePath(name)).exists(".publishing");
        if (published == 2) break;
        require(timer.elapsed() < 10000, "Concurrent writers did not reach publication");
        QThread::msleep(5);
    }
    if (completed != 2) loop.exec();
    for (auto *window : {&first, &second}) {
        require(window->currentFilePath() == results.filePath("alias_large_2ddwave_initial.ifcn")
                && window->findChild<GateLevelMapping *>()->nodes.size() == 3,
                "Concurrent run opened the wrong circuit or exposed its private path");
    }
    const auto initial = readFile(first.currentFilePath());
    QByteArray area;
    for (const auto &goal : {QStringLiteral("area"), QStringLiteral("initial"),
                             QStringLiteral("area"), QStringLiteral("initial")}) {
        completed = 0;
        for (auto *window : {&first, &second})
            window->layoutHandler()->selectWaveGoal(goal, 0, "cpu");
        if (completed != 2) loop.exec();
        const auto path = results.filePath("alias_large_2ddwave_" + goal + ".ifcn");
        if (area.isEmpty()) area = readFile(path);
        const auto &expected = goal == "initial" ? initial : area;
        require(!expected.isEmpty() && readFile(path) == expected, "Cache switch reran the optimizer");
        for (auto *window : {&first, &second})
            require(window->currentFilePath() == path && window->layoutHandler()->waveGoal() == goal,
                    "Reopening a concurrently published cache loaded the wrong variant");
    }
}

void reopenCliResult(MainWindow &window, const QString &source, const QDir &results)
{
    const auto stem = results.filePath("alias_large_2ddwave_area");
    const auto report = stem + "_summary.json";
    const auto previous = readFile(report);
    QProcess cli;
    cli.start(qEnvironmentVariable("IFCN_LAYOUT_PYTHON"),
              {qEnvironmentVariable("IFCN_LAYOUT_ROOT") + "/src/algorithm/main/large_2ddwave.py",
               "--benchmark", source, "--output-dir", results.path(), "--objective", "area"});
    require(cli.waitForFinished(10000) && cli.exitCode() == 0, "CLI rerun failed");
    const auto replacement = readFile(report);
    require(!replacement.isEmpty() && replacement != previous, "CLI did not update the report");

    // Hold one report read open across publication, without relying on
    // the scheduler to interleave a large layout and the cache loader.
    require(QFile::remove(report) && ::mkfifo(QFile::encodeName(report).constData(), 0600) == 0,
            "Cannot stage concurrent report read");
    QEventLoop loop;
    auto *handler = window.layoutHandler();
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [](const QString &error) {
        qFatal("Cannot load a matching CLI result: %s", qPrintable(error));
    });
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, &QEventLoop::quit);
    handler->selectWaveGoal("area", 0, "cpu");
    QFile writer(report);
    require(writer.open(QIODevice::WriteOnly) && QFile::remove(report), "Cannot switch published report");
    writeFile(report, replacement);
    require(writer.write(previous) == previous.size(), "Cannot finish interrupted report read");
    writer.close();
    loop.exec();
    require(handler->waveGoal() == "area" && readFile(report) == replacement
            && window.currentFilePath() == stem + ".ifcn", "Cache switch recomputed the CLI result");
    handler->selectWaveGoal("initial", 0, "cpu");
    loop.exec();
}

void rejectSubstitutedPair(MainWindow &window, const QDir &results)
{
    // A matching full digest in a replacement report must not authorize
    // changes to the cached circuit, even with unchanged scores and paths.
    const auto stem = results.filePath("alias_large_2ddwave_area");
    const auto layout = readFile(stem + ".ifcn");
    const auto report = readFile(stem + "_summary.json");
    auto changed = layout;
    changed.replace("#circuit name: alias.v", "#circuit name: other.v");
    require(changed != layout, "Missing name in saved layout");
    auto data = QJsonDocument::fromJson(report).object();
    data["run_id"] = "different-run";
    data["ifcn_sha256"] = QString::fromLatin1(QCryptographicHash::hash(changed, QCryptographicHash::Sha256).toHex());
    writeFile(stem + ".ifcn", changed);
    writeFile(stem + "_summary.json", QJsonDocument(data).toJson());
    QEventLoop loop;
    auto *handler = window.layoutHandler();
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, &QEventLoop::quit);
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [] {
        qFatal("Accepted a substituted circuit and report");
    });
    handler->selectWaveGoal("area", 0, "cpu");
    loop.exec();
    require(handler->waveGoal() == "initial" && !handler->hasWaveLayout("area", 0, "cpu"),
            "Invalid cache did not leave the previous design active");
    writeFile(stem + ".ifcn", layout);
    writeFile(stem + "_summary.json", report);
}

void checkEditedClocks(MainWindow &window)
{
    const auto metric = [&](const QString &name) -> QString {
        const auto *table = window.layoutInfoTable;
        for (int row = 0; row < table->rowCount(); ++row)
            if (table->item(row, 0)->text() == name) return table->item(row, 1)->text();
        return {};
    };
    const auto count = metric("Clock tiles");
    const auto check = metric("Clock check");
    require(count.toInt() > 0 && check.contains("Tile template") && check.contains("success"), "Missing original clock validation");
    const auto original = [&] {
        require(metric("Clock scheme") == "2DDWave" && metric("Clock tiles") == count
                && metric("Clock check") == check && metric("Source clock scheme").isEmpty(),
                "Undo did not restore the original clock information");
    };
    const auto edited = [&](const QString &name) {
        require(metric("Clock scheme") == name && metric("Source clock scheme") == "2DDWave"
                && metric("Clock check") == "Not run" && metric("Clock matrix").isEmpty()
                && metric("Clock tiles") == QString::number(window.scene->clockRegions().size()),
                "Edited clock information still describes the source layout");
    };
    window.clearClockButton->click();
    edited("None");
    require(metric("Clock tiles") == "0", "Clearing the zones left a nonzero count");
    QMetaObject::invokeMethod(&window, "slotUndo");
    original();
    QMetaObject::invokeMethod(&window, "slotRedo");
    edited("None");
    QMetaObject::invokeMethod(&window, "slotUndo");
    original();
    for (auto response : {QMessageBox::Yes, QMessageBox::No}) {
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (prompt && prompt->objectName() == "syncClockSchemePhases") prompt->button(response)->click();
        });
        timer.start(10);
        for (auto *button : window.clockSchemeGroup->buttons())
            if (button->text() == "USE") button->click();
        timer.stop();
        edited("USE");
        QMetaObject::invokeMethod(&window, "slotUndo");
        original();
        QMetaObject::invokeMethod(&window, "slotRedo");
        edited("USE");
        QMetaObject::invokeMethod(&window, "slotUndo");
        original();
    }
}
}

int main(int argc, char **argv)
{
    QTemporaryDir directory;
    require(directory.isValid(), "Cannot create workspace");
    qputenv("XDG_CONFIG_HOME", directory.path().toUtf8());
    qputenv("XDG_DATA_HOME", directory.filePath("data").toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    require(argc == 2, "Missing RCA2 input path");
    checkGeneratedTabClose(directory, QString::fromLocal8Bit(argv[1]));
    const QString source = directory.filePath("alias.v");
    const QString target = directory.filePath("other.v");
    const QDir results(directory.filePath("alias_large_2ddwave"));
    writeFile(source, "module old(input a,output y); assign y=a; endmodule\n");
    writeFile(target, "module other(input a,b,output y); assign y=a&b; endmodule\n");
    checkSourceSaveAs(directory, source);
    checkReadOnlySources(directory);
    auto window = std::make_unique<MainWindow>();
    window->disableStartupRestore();
    run(*window, source, true);
    const auto *mapping = window->findChild<GateLevelMapping *>();
    require(mapping && mapping->nodes.size() == 2, "Wrong initial layout");
    const auto original = window->currentFilePath();
    const auto bytes = readFile(original);
    for (const auto &name : {QStringLiteral("alias.sv"), QStringLiteral("alias.sv.v")}) {
        const auto other = directory.filePath(name);
        require(QFile::copy(target, other), "Cannot create same-stem input");
        run(*window, other, true);
        const auto stem = name + "_large_2ddwave";
        require(mapping->nodes.size() == 3 && window->currentFilePath() ==
                directory.filePath(stem + "/" + stem + "_initial.ifcn") && readFile(original) == bytes,
                "Same-stem input overwrote an earlier result");
    }
    require(QFile::remove(source) && QFile::link(target, source), "Cannot create symbolic link");
    run(*window, source, true);
    require(mapping->nodes.size() == 3 && window->currentFilePath() ==
            results.filePath("alias_large_2ddwave_initial.ifcn"), "Opened the old circuit for a symlink");

    simultaneousRuns(*window, source, results);
    reopenCliResult(*window, source, results);
    rejectSubstitutedPair(*window, results);
    checkEditedClocks(*window);

    // Changing the selected file before Python starts must not publish
    // a different input under the run launched by this window.
    const auto unchanged = readFile(original);
    const auto before = readFile(target);
    auto change = QObject::connect(window->layoutHandler(), &VerilogHandler::operationStarted,
                                   window.get(), [&] {
        writeFile(target, "module alt(input a,output y); assign y=~a; endmodule\n");
    });
    run(*window, source, false);
    QObject::disconnect(change);
    require(readFile(original) == unchanged, "A changed input replaced the last successful layout");
    writeFile(target, before);

    // A helper returning success without generating anything must not make
    // the matching report from the previous request current again.
    const auto python = qgetenv("IFCN_LAYOUT_PYTHON");
    qputenv("IFCN_LAYOUT_PYTHON", "/bin/true");
    run(*window, source, false);
    qputenv("IFCN_LAYOUT_PYTHON", python);

    // Keep the long list in one metadata line, as written by the exporter.
    QByteArray taps("module taps(input a, output ");
    QByteArray assignments;
    QByteArray previous("a");
    for (int i = 0; i < 8000; ++i) {
        const auto name = "y" + QByteArray::number(i);
        if (i) taps += ',';
        taps += name;
        assignments += "assign " + name + "=~" + previous + ";\n";
        previous = name;
    }
    const auto many = directory.filePath("taps.v");
    writeFile(many, taps + ");\n" + assignments + "endmodule\n");
    run(*window, many, true);
    require(mapping->nodes.size() == 8001 && window->mapIfcnFile(window->currentFilePath(), false)
            && mapping->nodes.size() == 8001, "Auto-load or reopen failed for 8,000 outputs");

    // Make a real child of the Python backend stay in the mapping phase
    // until close is accepted. The solver remains the regular binary.
    const auto mapper = directory.filePath("ifcn_mapping_metrics");
    const auto pidFile = directory.filePath("mapper.pid");
    const auto solver = QFileInfo(QString::fromUtf8(qgetenv("IFCN_MAPPING_METRICS_EXE")))
                        .absoluteDir().filePath("ifcn_large_2ddwave");
    require(QFile::link(solver, directory.filePath("ifcn_large_2ddwave")), "Missing solver");
    writeFile(mapper, "#!/bin/sh\necho $$ > \"$IFCN_TEST_PID\"\nexec sleep 30\n");
    require(QFile::setPermissions(mapper, QFile::ReadOwner | QFile::ExeOwner), "Cannot set helper mode");
    qputenv("IFCN_MAPPING_METRICS_EXE", mapper.toUtf8());
    qputenv("IFCN_TEST_PID", pidFile.toUtf8());
    LayoutOptions options;
    options.method = LayoutMethod::Large2DDWave;
    window.reset();
    const auto checkClose = [&](MainWindow *editor, QWidget &host) {
        require(editor != nullptr, "Missing editor");
        editor->disableStartupRestore();
        host.show();
        editor->layoutHandler()->runLayout(source, options);
        QElapsedTimer timer;
        timer.start();
        while (readFile(pidFile).trimmed().isEmpty() && timer.elapsed() < 10000) {
            app.processEvents();
            QThread::msleep(5);
        }
        const auto pid = readFile(pidFile).trimmed().toInt();
        require(pid > 0 && QFile::remove(pidFile), "Mapping helper never started");
        require(host.close(), "Window rejected close");
        // close() need not destroy either the editor or its tab host.
        const QString cmdline = QString("/proc/%1/cmdline").arg(pid);
        timer.restart();
        while (!readFile(cmdline).isEmpty() && timer.elapsed() < 1000) QThread::msleep(5);
        require(readFile(cmdline).isEmpty(), "Closing the window left the mapper running");
        require(results.entryList({".large-*"}, QDir::Dirs | QDir::Hidden).isEmpty(),
                "Closing the window left temporary files");
        require(results.exists("alias_large_2ddwave_initial.ifcn"), "Closing removed the completed result");
    };
    MainWindow standalone;
    checkClose(&standalone, standalone);
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    checkClose(host.findChild<MainWindow *>(), host);
}
