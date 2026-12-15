#include "ui/mainwindow/MainWindow.h"
#include <QTabWidget>

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTableWidget>
#include <QTemporaryDir>
#include <cassert>

namespace {
QString layoutInfo(const QTableWidget &table, const QString &label)
{
    for (int row = 0; row < table.rowCount(); ++row) {
        if (table.item(row, 0) && table.item(row, 0)->text() == label && table.item(row, 1))
            return table.item(row, 1)->text();
    }
    qFatal("Missing Layout Info field: %s", qPrintable(label));
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-max-compaction-test");
    const auto source = dir.filePath("xor2_demo.v");
    assert(argc == 3 && QFile::copy(QString::fromLocal8Bit(argv[1]), source));

    // A prior fixed-clock run of the same circuit must survive compaction.
    const QDir normal(dir.filePath("xor2_demo_normal_graph_draw"));
    assert(normal.mkpath("."));
    QFile prior(normal.filePath("xor2_demo_normal_graph_draw.ifcn"));
    const QByteArray original("existing fixed-clock layout");
    assert(prior.open(QIODevice::WriteOnly));
    assert(prior.write(original) == original.size());
    prior.close();

    MainWindow window;
    window.disableStartupRestore();
    window.show();
    auto *handler = window.layoutHandler();
    bool finished = false;
    QObject::connect(handler, &VerilogHandler::operationFinished, &window, [&] { finished = true; });
    QObject::connect(handler, &VerilogHandler::operationFailed, &window, [](const QString &reason) {
        qFatal("2DDWave-LGD failed: %s", qPrintable(reason));
    });
    LayoutOptions options;
    options.method = LayoutMethod::MaxCompaction2DDWave;
    handler->runLayout(source, options);
    assert(finished);
    assert(window.schematicTabs->isTabEnabled(0) && window.schematicTabs->isTabEnabled(1));

    const QDir output(dir.filePath("xor2_demo_max_compaction"));
    const QFileInfo mapped(output.filePath("xor2_demo_max_compaction.ifcn"));
    assert(mapped.isFile() && mapped == QFileInfo(window.currentFilePath()));
    assert(QFileInfo(output.filePath("xor2_demo_max_compaction_summary.json")).isFile());
    assert(normal.entryList(QDir::Files).size() == 1);
    assert(prior.open(QIODevice::ReadOnly) && prior.readAll() == original);
    assert(window.scene->isClockGridVisible() && !window.scene->clockRegions().isEmpty());
    assert(window.layoutInfoTable);
    const auto &table = *window.layoutInfoTable;
    assert(layoutInfo(table, "Algorithm") == "2DDWave-LGD Max");
    assert(layoutInfo(table, "Clock scheme") == "2DDWave");
    const auto sync = layoutInfo(table, "Input sync");
    assert(sync == "Aligned");
    assert(layoutInfo(table, "Area reduction").endsWith('%'));
    assert(layoutInfo(table, "Physical check") == "Not run");

    // FA can compact across an input cycle boundary. Even then the geometry
    // should open, and a timing failure must remain visible after mapping.
    const auto adder = dir.filePath("FA.v");
    assert(QFile::copy(QString::fromLocal8Bit(argv[2]), adder));
    finished = false;
    handler->runLayout(adder, options);
    assert(finished);
    QFile summary(dir.filePath("FA_max_compaction/FA_max_compaction_summary.json"));
    assert(summary.open(QIODevice::ReadOnly));
    const auto result = QJsonDocument::fromJson(summary.readAll()).object();
    assert(result.value("geometry_legal").toBool());
    assert(result.value("input_sync_ok").isBool());
    const bool aligned = result.value("input_sync_ok").toBool();
    assert(result.value("layout_legal").toBool() == aligned);
    assert(layoutInfo(table, "Input sync") == (aligned ? "Aligned" : "Misaligned"));
    assert(layoutInfo(table, "Physical check") == "Not run");
    // The standard flow uses the same clock, with a distinct algorithm ID.
    const auto standard = dir.filePath("standard.v");
    assert(QFile::copy(QString::fromLocal8Bit(argv[1]), standard));
    options.method = LayoutMethod::Fixed2DDWave;
    finished = false;
    handler->runLayout(standard, options);
    assert(finished);
    assert(window.schematicTabs->isTabEnabled(0) && window.schematicTabs->isTabEnabled(1));
    assert(layoutInfo(table, "Algorithm") == "2DDWave-LGD");
    assert(layoutInfo(table, "Clock scheme") == "2DDWave");
    QFile exported(window.currentFilePath());
    assert(exported.open(QIODevice::ReadOnly));
    assert(exported.readAll().contains("#algorithm: normal_2ddwave\n"));
    QDirIterator waveforms(dir.path(), {"*.rst"}, QDir::Files, QDirIterator::Subdirectories);
    assert(!waveforms.hasNext());
}
