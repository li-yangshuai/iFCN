#include "ui/mainwindow/MainWindow.h"
#include "ui/widgets/LayoutDialog.h"
#include <QTabWidget>

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>

namespace {
QString metric(MainWindow &window, const QString &name)
{
    const auto *table = window.layoutInfoTable;
    for (int row = 0; row < table->rowCount(); ++row)
        if (table->item(row, 0)->text() == name) return table->item(row, 1)->text();
    qFatal("Missing sequential result row: %s", qPrintable(name));
}

void run(MainWindow &window, const QString &source, const LayoutOptions &options, bool expectSuccess,
         const QString &expectedError = {})
{
    auto *handler = window.layoutHandler();
    auto *mapping = window.findChild<GateLevelMapping *>();
    assert(mapping);
    const auto previousPath = window.currentFilePath();
    QEventLoop loop;
    int loads = 0;
    bool completed = false;
    bool succeeded = false;
    QString error;
    QObject::connect(mapping, &GateLevelMapping::mappingLoaded, &loop, [&] { ++loads; });
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
        assert(!completed);
        completed = succeeded = true;
        loop.quit();
    });
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [&](const QString &reason) {
        assert(!completed);
        completed = true;
        error = reason;
        loop.quit();
    });
    // Running RTL synthesis and searching multiple feedback paths can take
    // longer than a single cut-netlist run, especially in a debug build.
    QTimer::singleShot(60000, &loop, &QEventLoop::quit);
    handler->runLayout(source, options);
    if (!completed) loop.exec();
    if (!completed) qFatal("Timed out running sequential placement for %s", qPrintable(source));
    if (expectSuccess && !succeeded) qFatal("Sequential layout failed: %s", qPrintable(error));
    assert(succeeded == expectSuccess);
    if (succeeded || !previousPath.isEmpty()) {
        assert(window.schematicTabs->isTabEnabled(0) && window.schematicTabs->isTabEnabled(1));
        assert(window.schematicTabs->tabText(0) == "Logic (D/Q)");
    }
    if (!succeeded) {
        assert(!error.trimmed().isEmpty() && loads == 0);
        assert(error.contains(expectedError));
        assert(window.currentFilePath() == previousPath);
        return;
    }

    assert(loads == 1 && mapping->hasExplicitMappingMode());
    assert(mapping->resolvedMappingMode() == MappingMode::Sequential);
    const QFileInfo output(window.currentFilePath());
    assert(output.isFile() && output.suffix() == "ifcn");
    assert(output.absoluteFilePath().startsWith(QFileInfo(source).absolutePath() + "/"));
    assert(metric(window, "Algorithm") == LayoutMethods::title(options.method));
    const auto ii = metric(window, "II (epochs)");
    assert(options.iiCandidates.split(',').contains(ii));
    assert(ii == mapping->metadata.value("initiation interval epochs"));
    assert(metric(window, "Phase check") == "Passed");
    assert(metric(window, "Tile phase DRC") == "Passed");
    assert(metric(window, "Phase count") == "4");
    assert(metric(window, "Clock scheme") == (options.useFixedClock ? "USE" : "Layout-driven"));
    if (options.method == LayoutMethod::CyclicFeedback)
        assert(metric(window, "Align outputs") == (options.alignStateOutputs ? "Yes" : "No"));
    assert(mapping->metadata.value("max same phase tiles").toInt() == options.maxSamePhase);
    assert(!mapping->nodes.isEmpty() && !mapping->routes.isEmpty());
    assert(!window.scene->clockRegions().isEmpty());
    auto *selected = window.clockSchemeGroup->checkedButton();
    if (options.useFixedClock) {
        assert(selected && selected->text() == "USE" && window.scene->isClockGridVisible());
        GridChessboard board(CLOCK_SCHEME::USE, {0, 0}, {4, 4});
        for (const auto &region : window.scene->clockRegions()) {
            const int x = (region.x - 240) / 100, y = (region.y - 240) / 100;
            assert(region.phase == board.getCoorPos_Phase(x, y) - 1);
        }
    } else {
        assert(!selected);
    }
    int cells = 0;
    for (const auto &layer : window.scene->fastCellsByLayer()) cells += layer.size();
    assert(cells > 0);

    int feedbackRoutes = 0;
    for (auto it = mapping->routes.cbegin(); it != mapping->routes.cend(); ++it) {
        assert(mapping->routeIterationDistances.contains(it.key()));
        const unsigned distance = mapping->routeIterationDistances.value(it.key());
        assert(distance <= 1);
        feedbackRoutes += distance;
    }
    assert((feedbackRoutes > 0) == (options.method == LayoutMethod::CyclicFeedback));
    assert(metric(window, "Feedback routes").toInt() == feedbackRoutes);
}
}

int main(int argc, char **argv)
{
    QTemporaryDir temp(QDir::tempPath() + "/ifcn sequential XXXXXX");
    assert(temp.isValid());
    qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("PYTHONDONTWRITEBYTECODE", "1");
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-sequential-layout-test");
    assert(argc == 2);
    const QDir fixtures(QString::fromLocal8Bit(argv[1]));
    const auto cut = temp.filePath("toggle_ff_cut.v");
    assert(QFile::copy(fixtures.filePath("toggle_ff_cut.v"), cut));
    MainWindow window;
    window.disableStartupRestore();
    window.show();

    LayoutOptions options;
    options.method = LayoutMethod::RegisterCut;
    options.statePairs = "d:q";
    options.iiCandidates = "8";
    options.maxSamePhase = 4;
    options.cutSpacing = 5;
    options.feedbackSpacing = 2;
    run(window, cut, options, true);
    const auto cutOutput = window.currentFilePath();

    options.method = LayoutMethod::CyclicFeedback;
    options.statePairs.clear();
    options.iiCandidates = "4,8,12,16";
    run(window, cut, options, true);
    assert(window.currentFilePath() != cutOutput);
    assert(metric(window, "II (epochs)") == "4");

    // This same source already has a successful result on disk. An invalid
    // boundary or an infeasible II must never reload it as a new solution.
    options.statePairs = "missing:q";
    run(window, cut, options, false);
    options.statePairs = "d:q";
    options.iiCandidates = "8";
    run(window, cut, options, false);
    assert(metric(window, "II (epochs)") == "4");

    options.iiCandidates = "4,8,12,16";
    options.useFixedClock = options.alignStateOutputs = options.feedbackPlacementSeeds = true;
    run(window, cut, options, true);
    assert(metric(window, "State boundaries") == "1");

    // Switching back to layout-driven clocking clears the fixed template.
    // Exercise a cut design with custom ports and a comment containing "always".
    const auto custom = temp.filePath("named.v");
    QFile file(custom);
    assert(file.open(QIODevice::WriteOnly));
    file.write("// always use Q as current state\n"
               "module named(current, next); input current; output next; assign next=~current; endmodule\n");
    file.close();
    options = LayoutOptions{};
    options.method = LayoutMethod::RegisterCut;
    run(window, custom, options, false);
    options.statePairs = " next : current ";
    run(window, custom, options, true);
    options.statePairs.clear();
    const auto numbered = temp.filePath("enable_hold_ff_cut.v");
    assert(QFile::copy(fixtures.filePath("enable_hold_ff_cut.v"), numbered));
    run(window, numbered, options, true);
    assert(metric(window, "State boundaries") == "1");

    const auto yosys = qEnvironmentVariable("IFCN_YOSYS", "yosys");
    const auto rtl = temp.filePath("toggle_ff.v");
    assert(QFile::copy(fixtures.filePath("toggle_ff.v"), rtl));
    const auto saved = qgetenv("IFCN_YOSYS");
    qputenv("IFCN_YOSYS", temp.filePath("missing-yosys").toUtf8());
    run(window, rtl, options, false, "IFCN_YOSYS");
    if (saved.isNull()) qunsetenv("IFCN_YOSYS");
    else qputenv("IFCN_YOSYS", saved);
    if (QStandardPaths::findExecutable(yosys).isEmpty() ||
        QStandardPaths::findExecutable("python3").isEmpty()) {
        qInfo("Skipping optional RTL synthesis checks (Yosys and Python 3 required).");
        return 0;
    }
    options = LayoutOptions{};
    for (auto method : {LayoutMethod::RegisterCut, LayoutMethod::CyclicFeedback}) {
        options.method = method;
        run(window, rtl, options, true);
        assert(metric(window, "State boundaries") == "1");
    }
    const auto ascending = temp.filePath("ascending.v");
    QFile asc(ascending);
    assert(asc.open(QIODevice::WriteOnly));
    asc.write("module asc(input clk, input [0:3] d, output reg q);\n"
              "initial q = 1'b0; always @(posedge clk) q <= d[0] | q; endmodule\n");
    asc.close();
    options.method = LayoutMethod::RegisterCut;
    run(window, ascending, options, true);
    QFile savedReport(window.currentFilePath() + ".json");
    assert(savedReport.open(QIODevice::ReadOnly));
    const auto report = QJsonDocument::fromJson(savedReport.readAll()).object();
    const auto manifest = report["state_manifest"].toObject();
    const auto inputs = manifest["cut_dag"].toObject()["primary_inputs"].toArray();
    assert(inputs.size() == 1 && inputs.first().toObject()["signal"] == "d[0]");
    assert(inputs.first().toObject()["bit"].toInt(-1) == 0);
    assert(manifest["state_boundaries"].toArray().first().toObject()["init"] == "0");
    options.method = LayoutMethod::CyclicFeedback;

    // Two state pairs must both survive the RTL manifest and CLI handoff.
    const auto johnson = temp.filePath("johnson2_sync.v");
    assert(QFile::copy(fixtures.filePath("johnson2_sync.v"), johnson));
    run(window, johnson, options, true);
    assert(metric(window, "State boundaries") == "2");

    // Losing clock information when translating to D:Q pairs must not turn
    // independent registers into a validated single-clock result.
    const auto multiple = temp.filePath("two_clocks.v");
    QFile multi(multiple);
    assert(multi.open(QIODevice::WriteOnly));
    multi.write("module two_clocks(input clk1, clk2, output reg a, b);\n"
                "always @(posedge clk1) a <= ~b;\n"
                "always @(posedge clk2) b <= a;\n"
                "endmodule\n");
    multi.close();
    run(window, multiple, options, false, "single clock domain");
}
