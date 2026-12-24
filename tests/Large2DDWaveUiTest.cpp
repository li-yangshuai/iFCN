#include "ui/mainwindow/MainWindow.h"

#include <QApplication>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTableWidget>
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
    handler->runLayout(source, options);
    require(error.isEmpty(), qPrintable(error));
    require(finished == 0, "The optimizer blocked the UI thread");
    loop.exec();
    require(error.isEmpty(), qPrintable(error));
    require(finished == 1 && stages >= 3, "Missing Large progress or completion");

    const auto base = dir.filePath("test c432_large_2ddwave/test c432_large_2ddwave");
    const auto path = base + ".ifcn";
    const auto fileData = contents(path);
    const auto report = QJsonDocument::fromJson(contents(base + "_summary.json")).object();
    require(report["layout_legal"].toBool() && report["input_sync_ok"].toBool()
            && report["repeat_crossings"].toInt(-1) == 0 && report["checks"].toArray().size() >= 18,
            "Large must validate the final layout");
    require(window.currentFilePath() == path && !window.isGatePreview(), "Missing mapped circuit");
    const auto *table = window.layoutInfoTable;
    require(metric(table, "Algorithm") == "2DDWave-LGD Large" && metric(table, "Nodes") == "506"
            && metric(table, "Input sync") == "Aligned" && metric(table, "Repeat crossings") == "0"
            && metric(table, "Critical path").toInt() == report["critical_path"].toInt()
            && metric(table, "Cross").toInt() > 0, "Incorrect Layout Info");
    const auto cells = metric(table, "Current cells").toInt();
    require(cells > 0 && window.scene->usesFastCells(), "No cells drawn");

    // Exercise the multi-million-cell display path without allocating such a layout.
    qputenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", "1");
    qputenv("IFCN_MAX_INTERACTIVE_LAYOUT_AREA", "1");
    require(window.mapIfcnFile(path, false) && window.isGatePreview(), "Missing gate preview");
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
    QFile bad(source);
    require(bad.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot replace input");
    bad.write("invalid verilog");
    bad.close();
    handler->runLayout(source, options);
    if (error.isEmpty()) loop.exec();
    require(!error.isEmpty() && finished == 1 && contents(path) == fileData
            && metric(table, "Current cells").toInt() == cells, "Failed run replaced the layout");
}
