#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include "ui/UiScale.h"
#include "ui/widgets/DesktopTray.h"
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSslSocket>
#include <QTimer>
#include <QToolButton>
#include <QtGlobal>
#include <cmath>
#include <cstdio>
#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif
#include <stdexcept>
#include "ui/chatfcn/ChatModel.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/mainwindow/DesignFile.h"
#include "ui/widgets/CircuitSchematicView.h"
#include "ui/widgets/LayeredStructure3DView.h"
#include "ui/widgets/UpdateDialog.h"

namespace {
QIcon windowIcon()
{
#ifdef Q_OS_WIN
    // Use the same pixel-aligned taskbar sizes as the Windows launcher.
    QIcon shell(":/icons/ifcn.ico");
    if (!shell.availableSizes().isEmpty()) return shell;
#endif
    QIcon icon(":/icons/ifcn-small.png");
    icon.addFile(":/icons/ifcn.png");
    return icon;
}

void configureBundledRuntime()
{
    const QDir binaryDir(QCoreApplication::applicationDirPath());
#ifdef Q_OS_MACOS
    const QString graphvizPlugins = binaryDir.absoluteFilePath(QStringLiteral("../PlugIns/graphviz"));
    if (QDir(graphvizPlugins).exists() && !qEnvironmentVariableIsSet("GVBINDIR")) {
        qputenv("GVBINDIR", graphvizPlugins.toLocal8Bit());
    }
#endif
#ifdef Q_OS_MACOS
    const QDir bundle(binaryDir.absoluteFilePath(QStringLiteral("../Resources")));
#else
    const QDir bundle(binaryDir.absoluteFilePath(QStringLiteral("..")));
#endif

    const auto useIfUnset = [](const char *name, const QString &value) {
        if (!qEnvironmentVariableIsSet(name)) qputenv(name, value.toLocal8Bit());
    };
    const QString backend = bundle.filePath(QStringLiteral("src/layout/backend"));
    if (QDir(backend).exists()) {
        useIfUnset("IFCN_LAYOUT_ROOT", backend);
        if (bundle.exists(QStringLiteral("python/lib")))
            useIfUnset("IFCN_LAYOUT_BINDINGS_DIR", bundle.filePath(QStringLiteral("python/lib")));
    }
#ifdef Q_OS_WIN
    const QString metrics = binaryDir.filePath(QStringLiteral("ifcn_mapping_metrics.exe"));
    const QString python = bundle.filePath(QStringLiteral("runtime/python/bin/python.exe"));
    if (QFileInfo::exists(python) && !qEnvironmentVariableIsSet("IFCN_LAYOUT_PYTHON")) {
        qputenv("IFCN_LAYOUT_PYTHON", python.toLocal8Bit());
        useIfUnset("PYTHONHOME", bundle.filePath(QStringLiteral("runtime/python")));
    }
    if (binaryDir.exists(QStringLiteral("graphviz"))) {
        useIfUnset("GVBINDIR", binaryDir.filePath(QStringLiteral("graphviz")));
    }
    if (bundle.exists(QStringLiteral("etc/fonts"))) {
        useIfUnset("FONTCONFIG_PATH", bundle.filePath(QStringLiteral("etc/fonts")));
    }
    qputenv("PATH", (binaryDir.absolutePath() + QLatin1Char(';')
                     + qEnvironmentVariable("PATH")).toLocal8Bit());
#else
    const QString metrics = binaryDir.filePath(QStringLiteral("ifcn_mapping_metrics"));
#endif
    if (QFileInfo::exists(metrics)) useIfUnset("IFCN_MAPPING_METRICS_EXE", metrics);
    useIfUnset("MPLCONFIGDIR", QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                                  + QStringLiteral("/matplotlib"));
}

bool consoleLoggingEnabled()
{
    if (qEnvironmentVariableIsSet("IFCN_UI_SCREENSHOT_INPUT")
        || qEnvironmentVariableIsSet("IFCN_UI_SCREENSHOT_VIEW")) {
        return true;
    }
    const char *value = std::getenv("IFCN_ENABLE_CONSOLE_LOG");
    if (value == nullptr) {
        return false;
    }
    const QByteArray flag(value);
    return flag == "1" || flag.toLower() == "true" || flag.toLower() == "yes";
}

void silentQtMessageHandler(QtMsgType type,
                            const QMessageLogContext &,
                            const QString &)
{
    if (type == QtFatalMsg) {
        std::abort();
    }
}

void silenceProcessConsole()
{
#ifdef Q_OS_WIN
    constexpr const char *nullDevice = "NUL";
#else
    constexpr const char *nullDevice = "/dev/null";
#endif
    (void)std::freopen(nullDevice, "w", stdout);
    (void)std::freopen(nullDevice, "w", stderr);
}

QString readScreenshotInput(const QString &path)
{
    QFile input(path);
    if (!QFileInfo(path).isFile() || !input.open(QIODevice::ReadOnly | QIODevice::Text)) {
        throw std::runtime_error(QStringLiteral("Cannot read screenshot input: %1")
                                     .arg(path).toStdString());
    }
    const QString text = QString::fromUtf8(input.readAll());
    if (text.trimmed().isEmpty()) {
        throw std::runtime_error("Screenshot input is empty");
    }
    return text;
}

void captureRequestedView(QApplication &app, TabbedMainWindow &mainWindow)
{
    try {
        const QString path = qEnvironmentVariable("IFCN_UI_SCREENSHOT").trimmed();
        const QString inputPath = qEnvironmentVariable("IFCN_UI_SCREENSHOT_INPUT").trimmed();
        const QString viewName = qEnvironmentVariable("IFCN_UI_SCREENSHOT_VIEW").trimmed();
        const QString sourcePath = qEnvironmentVariable("IFCN_UI_SOURCE_FILE").trimmed();
        const QStringList supportedViews = {"source", "layout", "schematic", "structure", "waveform",
                                            "algorithms", "export-menu"};
        const bool menuCapture = viewName == "algorithms" || viewName == "export-menu";
        const bool fullWindowCapture = qEnvironmentVariable("IFCN_UI_SCREENSHOT_FULL_WINDOW") == QStringLiteral("1")
            && viewName != "waveform" && !menuCapture;
        QSize requestedSize;
        const QString sizeSetting = qEnvironmentVariable("IFCN_UI_SCREENSHOT_SIZE").trimmed();
        if (!sizeSetting.isEmpty()) {
            const QRegularExpression sizePattern(QStringLiteral("\\A(\\d{3,4})[xX](\\d{3,4})\\z"));
            const auto sizeMatch = sizePattern.match(sizeSetting);
            const int width = sizeMatch.captured(1).toInt();
            const int height = sizeMatch.captured(2).toInt();
            if (!sizeMatch.hasMatch() || width < 640 || width > 4096 || height < 480 || height > 2160) {
                throw std::runtime_error("IFCN_UI_SCREENSHOT_SIZE must be WIDTHxHEIGHT, with width 640..4096 and height 480..2160");
            }
            requestedSize = QSize(width, height);
            mainWindow.resize(requestedSize);
        }
        if (path.isEmpty() || inputPath.isEmpty() || !supportedViews.contains(viewName)
            || QFileInfo(path).suffix().compare("png", Qt::CaseInsensitive) != 0) {
            throw std::runtime_error("Set IFCN_UI_SCREENSHOT=<output.png>, IFCN_UI_SCREENSHOT_INPUT=<input>, and IFCN_UI_SCREENSHOT_VIEW=source|layout|schematic|structure|waveform|algorithms|export-menu");
        }
        const QFileInfo inputInfo(inputPath);
        const QString suffix = inputInfo.suffix().toLower();
        const QString inputText = viewName == "waveform" ? QString() : readScreenshotInput(inputPath);
        const QString sourceText = sourcePath.isEmpty() ? QString() : readScreenshotInput(sourcePath);
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
            throw std::runtime_error("Cannot create screenshot output directory");
        }

        MainWindow *editor = nullptr;
        QWidget *captureWidget = &mainWindow;
        if (viewName == "waveform") {
            if (suffix != "rst") throw std::runtime_error("Waveform capture requires a simulation .rst file");
            auto *waveform = new WaveformWindow(nullptr, inputInfo.absoluteFilePath());
            if (!waveform->visibleTraceCount()) {
                delete waveform;
                throw std::runtime_error("Waveform input contains no valid traces");
            }
            captureWidget = waveform;
            captureWidget->resize(1600, 1040);
        } else if (viewName == "source" || (menuCapture && suffix == "v")) {
            if (suffix != "v") throw std::runtime_error("Source capture requires a Verilog .v file");
            editor = mainWindow.openVerilogSourceInNewTab(inputText, inputInfo.absoluteFilePath());
            if (!menuCapture) captureWidget = editor->verilogSourceDock;
            if (!fullWindowCapture) {
                editor->verilogSourceEditor->setFont(UiScale::codeFont(14));
            }
        } else {
            if (suffix != "ifcn" && suffix != "qca") {
                throw std::runtime_error("Layout views require an .ifcn or .qca file");
            }
            editor = mainWindow.openFileInNewTab(inputInfo.absoluteFilePath());
            if (!editor) throw std::runtime_error("Could not open screenshot layout");
            bool hasCells = false;
            for (const auto &layer : editor->layers) hasCells = hasCells || !layer.isEmpty();
            for (const auto &layer : editor->scene->fastCellsByLayer()) hasCells = hasCells || !layer.isEmpty();
            if (!hasCells && !(editor->isGatePreview() && (viewName == "layout" || viewName == "schematic")))
                throw std::runtime_error("Screenshot input did not load any circuit cells");
            if (!sourcePath.isEmpty()) {
                editor->setVerilogSourceContent(sourceText, QFileInfo(sourcePath).absoluteFilePath());
            }
            if (viewName == "layout" && !fullWindowCapture) {
                editor->phaseCodecDock->hide();
                if (editor->circuitSchematicView->scene()->items().isEmpty()) {
                    editor->circuitSchematicDock->hide();
                }
            }
            if (viewName == "schematic") {
                if (editor->circuitSchematicView->scene()->items().isEmpty()) {
                    throw std::runtime_error("Input has no gate-level schematic");
                }
                captureWidget = editor->circuitSchematicDock;
            } else if (viewName == "structure") {
                editor->phaseCodec3DButton->click();
                captureWidget = editor->structure3DDock;
            }
        }

        QMenu *captureMenu = nullptr;
        QAction *highlightedAction = nullptr;
        if (menuCapture) {
            if (viewName == "algorithms") {
                auto *button = editor->findChild<QToolButton *>(QStringLiteral("primaryAlgorithmButton"));
                if (button != nullptr) captureMenu = button->menu();
            } else {
                captureMenu = editor->findChild<QMenu *>("viewMenu");
            }
            if (captureMenu == nullptr || captureMenu->actions().isEmpty()) {
                throw std::runtime_error("Requested screenshot menu is unavailable");
            }
            for (QAction *action : captureMenu->actions()) {
                const QString label = action->text().remove('&');
                if ((viewName == "algorithms" && label.startsWith(QStringLiteral("2DDWave")))
                    || (viewName == "export-menu" && action->objectName() == "exportCellLayout")) {
                    highlightedAction = action;
                    break;
                }
            }
            // Capture the real popup without triggering any menu action. In
            // particular, this must not start P&R or open a save dialog.
            captureWidget = captureMenu;
            captureMenu->popup(mainWindow.mapToGlobal(QPoint(40, 80)));
        }

        if (fullWindowCapture) {
            captureWidget = &mainWindow;
            // These are the same dock/splitter adjustments available by
            // dragging in the UI. Keep the panels attached to their editor.
            editor->resizeDocks({editor->circuitSchematicDock}, {460}, Qt::Horizontal);
            if (viewName == "structure"
                || ((viewName == "layout" || viewName == "schematic")
                    && editor->phaseCodecTable->rowCount() == 0)) {
                // The 3D view has already consumed the encoded phase map.
                // Close its editor panel to leave room for all three views.
                editor->phaseCodecDock->hide();
                editor->resizeDocks(QList<QDockWidget *>() << editor->circuitSchematicDock
                                      << editor->layoutInfoDock,
                                    QList<int>() << 430 << 570, Qt::Vertical);
            } else {
                editor->resizeDocks({editor->circuitSchematicDock, editor->layoutInfoDock},
                                    {420, 580}, Qt::Vertical);
            }
            editor->splitter->setSizes(QList<int>() << 184 << 360
                << qMax(400, mainWindow.width() - 1060));
            if (viewName == "structure") {
                editor->resizeDocks(QList<QDockWidget *>() << editor->structure3DDock,
                                    QList<int>() << 550, Qt::Vertical);
            }
        }

        // Host the actual dock in its own window for a readable, unclipped view,
        // including its native filename/title bar. Only this batch session changes.
        if (captureWidget != &mainWindow && viewName != "waveform" && !menuCapture) {
            auto *captureWindow = new QMainWindow;
            auto *dock = qobject_cast<QDockWidget *>(captureWidget);
            captureWindow->setWindowTitle(dock->windowTitle());
            captureWindow->addDockWidget(Qt::LeftDockWidgetArea, dock);
            dock->show();
            captureWidget = captureWindow;
            const int sourceHeight = editor == nullptr ? 360 : qBound(320,
                (editor->verilogSourceEditor->document()->blockCount() + 4)
                    * editor->verilogSourceEditor->fontMetrics().lineSpacing() + 100, 900);
            captureWidget->resize(viewName == "source" ? 1200 : 1400,
                                  viewName == "source" ? sourceHeight : 900);
        }
        if (requestedSize.isValid() && !menuCapture) captureWidget->resize(requestedSize);
        captureWidget->show();
        if (fullWindowCapture && (viewName == "source" || !sourcePath.isEmpty()))
            editor->verilogSourceDock->show();
        QTimer::singleShot(250, captureWidget, [editor, captureWidget, viewName, captureMenu, highlightedAction, fullWindowCapture]() {
            if (editor != nullptr) {
                if (fullWindowCapture) editor->layoutInfoTable->resizeRowsToContents();
                editor->centerViewOnItems();
                editor->circuitSchematicView->fitToCircuit();
                if (viewName == "structure") editor->structure3DView->fitToStructure();
            }
            if (captureMenu != nullptr) captureMenu->setActiveAction(highlightedAction);
            captureWidget->update();
        });
        QTimer::singleShot(800, captureWidget, [&app, captureWidget, path]() {
            if (!captureWidget->grab().save(path, "PNG")) {
                qCritical() << "Cannot save screenshot:" << path;
                app.exit(3);
                return;
            }
            qInfo() << "Screenshot saved:" << QFileInfo(path).absoluteFilePath();
            app.exit(0);
        });
    } catch (const std::exception &error) {
        qCritical() << "Screenshot failed:" << error.what();
        app.exit(2);
    }
}
} // namespace

int main(int argc,char *argv[])
{
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--version")) {
        std::printf("iFCN %s\n", IFCN_VERSION);
        return 0;
    }
    if (!consoleLoggingEnabled()) {
        qInstallMessageHandler(silentQtMessageHandler);
        silenceProcessConsole();
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling, true);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps, true);
#endif
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("iFCN"));
    app.setApplicationVersion(QStringLiteral(IFCN_VERSION));
    configureBundledRuntime();
    if (app.arguments().contains(QStringLiteral("--check-tls")))
        return QSslSocket::supportsSsl() ? 0 : 1;
    app.setStyle("Fusion");

    UiScale::initialize();
    app.setDesktopFileName("ifcn");
    app.setWindowIcon(windowIcon());

    const bool captureViewRequested = qEnvironmentVariableIsSet("IFCN_UI_SCREENSHOT_INPUT")
        || qEnvironmentVariableIsSet("IFCN_UI_SCREENSHOT_VIEW");
    if (!captureViewRequested && !qEnvironmentVariableIsSet("IFCN_UI_SCREENSHOT") && app.arguments().size() == 2) {
        const QFileInfo input(app.arguments().at(1));
        if (input.isFile() && input.suffix().compare("rst", Qt::CaseInsensitive) == 0) {
            WaveformWindow waveform(nullptr, input.absoluteFilePath());
            waveform.show();
            return app.exec();
        }
    }
    if (captureViewRequested) qputenv("IFCN_NONINTERACTIVE", QByteArrayLiteral("1"));
    const bool readKey = app.arguments().contains("--chatfcn-key-stdin");
    const bool showChat = readKey || app.arguments().contains("--chatfcn");
    if (readKey) {
        // Require an explicit destination for a piped credential. Never use
        // a service restored from another session for this purpose.
#ifdef Q_OS_WIN
        if (_isatty(_fileno(stdin))) return 2;
#else
        if (isatty(fileno(stdin))) return 2;
#endif
        const auto endpoint = qEnvironmentVariable("IFCN_CHATFCN_ENDPOINT").trimmed();
        QFile input;
        if (endpoint.isEmpty() || !input.open(stdin, QIODevice::ReadOnly)) return 2;
        const auto key = input.readLine(4098);
        if (key.size() > 4096 || !chatfcn::ChatModel::setSessionKey(endpoint, key.trimmed())) return 2;
    }
    TabbedMainWindow mainWindow(showChat ? TabbedMainWindow::InitialPage::FCN
                                        : TabbedMainWindow::InitialPage::Home);
    if (captureViewRequested) {
        for (MainWindow *editor : mainWindow.findChildren<MainWindow *>()) editor->disableStartupRestore();
        mainWindow.resize(1600, 900);
        mainWindow.show();
        QTimer::singleShot(0, &mainWindow, [&app, &mainWindow]() {
            captureRequestedView(app, mainWindow);
        });
        return app.exec();
    }
    const QString screenshotPath = qEnvironmentVariable("IFCN_UI_SCREENSHOT").trimmed();
    const auto environmentPath = [](const char *name, const char *legacyName) {
        const QString preferred = qEnvironmentVariable(name).trimmed();
        return preferred.isEmpty()
            ? qEnvironmentVariable(legacyName).trimmed() : preferred;
    };
    QString automaticMappingPath =
        qEnvironmentVariable("IFCN_AUTO_MAP_FILE").trimmed();
    const QString automaticExportPath = environmentPath(
        "IFCN_AUTO_EXPORT_CELL_LAYOUT", "IFCN_EXPORT_CELL_LAYOUT");
    const QString automaticStructure3DExportPath = environmentPath(
        "IFCN_AUTO_EXPORT_3D_LAYOUT", "IFCN_EXPORT_3D_STRUCTURE");
    const QString automaticSchematicExportPath = environmentPath(
        "IFCN_AUTO_EXPORT_CIRCUIT_SCHEMATIC", "IFCN_EXPORT_CIRCUIT_SCHEMATIC");
    const QString automaticGraphRenderPath = environmentPath(
        "IFCN_AUTO_GRAPH_RENDER_FILE", "IFCN_IRREGULAR_INPUT");
    QStringList inputPaths;
    const QStringList commandLine = app.arguments();
    for (int index = 1; index < commandLine.size(); ++index) {
        const QFileInfo input(commandLine[index]);
        const QString suffix = input.suffix().toLower();
        if (input.isFile()
            && (suffix == QStringLiteral("ifcn") || suffix == QStringLiteral("qca")
                || DesignFile::isMolecular(input.absoluteFilePath()))) {
            inputPaths.append(input.absoluteFilePath());
        }
    }
    if (automaticMappingPath.isEmpty() && !inputPaths.isEmpty()
        && (!automaticExportPath.isEmpty()
            || !automaticStructure3DExportPath.isEmpty()
            || !automaticSchematicExportPath.isEmpty())) {
        automaticMappingPath = inputPaths.last();
    }
    const bool automaticIoContraction =
        qEnvironmentVariableIntValue("IFCN_AUTO_CONTRACT_IO") != 0;
    const bool automaticIoRestore =
        qEnvironmentVariableIntValue("IFCN_AUTO_RESTORE_IO") != 0;
    const bool automaticExportRequested =
        !automaticMappingPath.isEmpty()
        || !automaticExportPath.isEmpty()
        || !automaticStructure3DExportPath.isEmpty()
        || !automaticSchematicExportPath.isEmpty();
    const bool automaticGraphRenderRequested =
        !automaticGraphRenderPath.isEmpty();
    if (automaticExportRequested || automaticGraphRenderRequested) {
        qputenv("IFCN_NONINTERACTIVE", QByteArrayLiteral("1"));
    }
    if (!screenshotPath.isEmpty() || automaticExportRequested
        || automaticGraphRenderRequested) {
        mainWindow.resize(1600, 900);
    }
    mainWindow.show();
    if (!automaticExportRequested && !automaticGraphRenderRequested) {
        for (const QString &inputPath : inputPaths) {
            mainWindow.openFileInNewTab(inputPath);
        }
        if (showChat) {
            auto *pages = qobject_cast<QStackedWidget *>(mainWindow.centralWidget());
            auto *editor = pages ? pages->currentWidget() : nullptr;
            if (auto *chat = editor ? editor->findChild<QAction *>("panel_chatfcn") : nullptr)
                chat->setChecked(true);
        }
    }

    // Non-interactive production Irregular-Clock Graph P&R run for CI and reproducible
    // paper assets.  The handler itself saves and maps the generated IFCN,
    // LaTeX, and cell-level SVG artifacts.
    if (automaticGraphRenderRequested) {
        qputenv("IFCN_IRREGULAR_BATCH", QByteArrayLiteral("1"));
        qputenv("IFCN_NONINTERACTIVE", QByteArrayLiteral("1"));
        QTimer::singleShot(0, &mainWindow,
            [&app, &mainWindow, automaticGraphRenderPath]() {
                const QFileInfo sourceInfo(automaticGraphRenderPath);
                if (!sourceInfo.isFile()
                    || sourceInfo.suffix().compare(
                           QStringLiteral("v"), Qt::CaseInsensitive) != 0) {
                    qCritical() << "Cannot load Verilog source file:"
                                << automaticGraphRenderPath;
                    app.exit(2);
                    return;
                }

                QFile sourceFile(sourceInfo.absoluteFilePath());
                if (!sourceFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    qCritical() << "Failed to read Verilog source:"
                                << sourceInfo.absoluteFilePath();
                    app.exit(3);
                    return;
                }
                const QString sourceText =
                    QString::fromUtf8(sourceFile.readAll());
                MainWindow *editor = mainWindow.openVerilogSourceInNewTab(
                    sourceText, sourceInfo.absoluteFilePath());
                if (editor == nullptr) {
                    qCritical() << "Failed to open Verilog source:"
                                << sourceInfo.absoluteFilePath();
                    app.exit(3);
                    return;
                }

                VerilogHandler *handler = editor->graphLayoutHandler();
                QObject::connect(
                    handler,
                    &VerilogHandler::operationFinished,
                    &app,
                    [&app](const QString &message) {
                        qInfo() << message;
                        app.exit(0);
                    });
                QObject::connect(
                    handler,
                    &VerilogHandler::operationFailed,
                    &app,
                    [&app](const QString &message) {
                        qCritical() << message;
                        app.exit(3);
                    });
                handler->runGraphRenderForFile(sourceInfo.absoluteFilePath());
            });
    }

    // Non-interactive cell-layout export for offscreen CI and reproducible figures.
    // Reuse the normal load/export paths; command-line input and legacy
    // export variable names remain supported for existing automation.
    if (automaticExportRequested && !automaticGraphRenderRequested) {
        QTimer::singleShot(0, &mainWindow,
            [&app, &mainWindow, automaticMappingPath, automaticExportPath,
             automaticStructure3DExportPath, automaticSchematicExportPath,
             automaticIoContraction, automaticIoRestore, screenshotPath]() {
                if (automaticMappingPath.isEmpty()
                    || (automaticExportPath.isEmpty()
                        && automaticStructure3DExportPath.isEmpty()
                        && automaticSchematicExportPath.isEmpty())) {
                    qCritical() << "IFCN_AUTO_MAP_FILE and at least one automatic export path must be set together.";
                    app.exit(2);
                    return;
                }

                const QFileInfo inputInfo(automaticMappingPath);
                const QString inputSuffix = inputInfo.suffix().toLower();
                if (!inputInfo.isFile() ||
                    (inputSuffix != QStringLiteral("ifcn") &&
                     inputSuffix != QStringLiteral("qca"))) {
                    qCritical() << "Cannot load cell-level source file:" << automaticMappingPath;
                    app.exit(2);
                    return;
                }

                const auto validateExportPath = [&app](const QString &path,
                                                       const QString &label) {
                    if (path.isEmpty()) {
                        return true;
                    }
                    const QFileInfo outputInfo(path);
                    const QString outputSuffix = outputInfo.suffix().toLower();
                    if (outputSuffix != QStringLiteral("pdf")
                        && outputSuffix != QStringLiteral("svg")) {
                        qCritical() << label << "export path must end in .pdf or .svg:"
                                    << path;
                        app.exit(2);
                        return false;
                    }
                    if (!QDir().mkpath(outputInfo.absolutePath())) {
                        qCritical() << "Cannot create" << label << "export directory:"
                                    << outputInfo.absolutePath();
                        app.exit(2);
                        return false;
                    }
                    return true;
                };
                if (!validateExportPath(automaticExportPath,
                                        QStringLiteral("Cell-level"))
                    || !validateExportPath(automaticStructure3DExportPath,
                                           QStringLiteral("3D structure"))
                    || !validateExportPath(automaticSchematicExportPath,
                                           QStringLiteral("Circuit schematic"))) {
                    return;
                }

                MainWindow *editor = mainWindow.openFileInNewTab(
                    inputInfo.absoluteFilePath(), false);
                if (editor == nullptr) {
                    qCritical() << "Failed to load cell-level layout:" << automaticMappingPath;
                    app.exit(3);
                    return;
                }
                if (automaticIoContraction) {
                    // Exercise the same control path as a toolbar click so CI
                    // also covers action/checkbox state rollback on no-change
                    // layouts.
                    editor->ioContractionCheckBox->setChecked(true);
                    if (!editor->ioContractionCheckBox->isChecked()) {
                        qCritical() << "IO contraction made no change for:" << automaticMappingPath;
                        app.exit(3);
                        return;
                    }
                }
                if (automaticIoContraction && automaticIoRestore) {
                    editor->ioContractionCheckBox->setChecked(false);
                }
                if (!automaticExportPath.isEmpty()) {
                    const QFileInfo outputInfo(automaticExportPath);
                    if (!editor->exportCellLevelLayout(outputInfo.absoluteFilePath())) {
                        qCritical() << "Failed to export mapped cell-level layout to:"
                                    << outputInfo.absoluteFilePath();
                        app.exit(3);
                        return;
                    }
                }
                if (!automaticStructure3DExportPath.isEmpty()) {
                    const QFileInfo structureInfo(automaticStructure3DExportPath);
                    if (!editor->exportStructure3DLayout(
                            structureInfo.absoluteFilePath())) {
                        qCritical() << "Failed to export 3D encoded structure to:"
                                    << structureInfo.absoluteFilePath();
                        app.exit(3);
                        return;
                    }
                }
                if (!automaticSchematicExportPath.isEmpty()) {
                    if (!editor->saveCircuitSchematicGraphic(automaticSchematicExportPath)) {
                        qCritical() << "Failed to export circuit schematic to:"
                                    << automaticSchematicExportPath;
                        app.exit(3);
                        return;
                    }
                }
                if (!screenshotPath.isEmpty()) {
                    const QFileInfo screenshotInfo(screenshotPath);
                    QDir().mkpath(screenshotInfo.absolutePath());
                    QCoreApplication::processEvents();
                    mainWindow.grab().save(screenshotInfo.absoluteFilePath());
                }

                if (!automaticExportPath.isEmpty()) {
                    qInfo() << "Cell-level layout exported to:"
                            << QFileInfo(automaticExportPath).absoluteFilePath();
                }
                if (!automaticStructure3DExportPath.isEmpty()) {
                    qInfo() << "3D encoded structure exported to:"
                            << QFileInfo(automaticStructure3DExportPath).absoluteFilePath();
                }
                app.exit(0);
            });
    }

    if (screenshotPath.isEmpty() && !qEnvironmentVariableIsSet("IFCN_NONINTERACTIVE") &&
        app.platformName() != "offscreen" && app.platformName() != "minimal") {
        new DesktopTray(&mainWindow);
        QTimer::singleShot(2000, &mainWindow, [&mainWindow] {
            UpdateDialog::checkOnStartup(&mainWindow);
        });
    }

    // Opt-in visual smoke hook for offscreen CI and local theme review.
    if (!screenshotPath.isEmpty() && !automaticExportRequested
        && !automaticGraphRenderRequested) {
        QTimer::singleShot(800, &mainWindow, [&app, &mainWindow, screenshotPath]() {
            const QFileInfo target(screenshotPath);
            QDir().mkpath(target.absolutePath());
            mainWindow.grab().save(screenshotPath);
            app.quit();
        });
    }

    return app.exec();
}
