#include "ui/mainwindow/MainWindow.h"
#include <QTabWidget>

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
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

    // Archived Max layouts remain readable, including geometry-only previews.
    const QDir archive(QString::fromLocal8Bit(argv[2]));
    const auto fixture = [&](const QString &name) {
        return archive.filePath(QStringLiteral("%1/Fixed-2DDWave-Max-Compaction__TOY__%1.ifcn").arg(name));
    };
    const QDir output(dir.filePath("xor2_demo_max_compaction"));
    assert(output.mkpath("."));
    const auto mapped = output.filePath("xor2_demo_max_compaction.ifcn");
    assert(QFile::copy(fixture("xor2_demo"), mapped));
    QFile prior(mapped);
    assert(prior.open(QIODevice::ReadOnly));
    const auto original = prior.readAll();
    prior.close();

    MainWindow window;
    window.disableStartupRestore();
    window.show();
    assert(window.mapIfcnFile(mapped, false));
    assert(QFileInfo(mapped) == QFileInfo(window.currentFilePath()));
    // Opening a standalone .ifcn supplies the routed view without a Verilog buffer.
    assert(window.schematicTabs->isTabEnabled(1));
    assert(window.scene->isClockGridVisible() && !window.scene->clockRegions().isEmpty());
    assert(window.layoutInfoTable);
    const auto &table = *window.layoutInfoTable;
    assert(layoutInfo(table, "Algorithm") == "2DDWave-LGD Max");
    assert(layoutInfo(table, "Clock scheme") == "2DDWave");
    assert(layoutInfo(table, "Input sync") == "Aligned");
    assert(layoutInfo(table, "Area reduction").endsWith('%'));
    assert(layoutInfo(table, "Physical check") == "Not run");

    const auto adder = dir.filePath("1bitAdderAOIG.ifcn");
    assert(QFile::copy(fixture("1bitAdderAOIG"), adder));
    assert(window.mapIfcnFile(adder, false));
    assert(window.schematicTabs->isTabEnabled(1));
    assert(layoutInfo(table, "Algorithm") == "2DDWave-LGD Max");
    assert(layoutInfo(table, "Input sync") == "Misaligned");
    assert(layoutInfo(table, "Physical check") == "Not run");

    // A new LGD run must preserve the old Max layout for the same source.
    auto *handler = window.layoutHandler();
    bool finished = false;
    QObject::connect(handler, &VerilogHandler::operationFinished, &window, [&] { finished = true; });
    QObject::connect(handler, &VerilogHandler::operationFailed, &window, [](const QString &reason) {
        qFatal("2DDWave-LGD failed: %s", qPrintable(reason));
    });
    LayoutOptions options;
    options.method = LayoutMethod::Fixed2DDWave;
    handler->runLayout(source, options);
    assert(finished);
    assert(window.schematicTabs->isTabEnabled(0) && window.schematicTabs->isTabEnabled(1));
    assert(layoutInfo(table, "Algorithm") == "2DDWave-LGD");
    assert(layoutInfo(table, "Clock scheme") == "2DDWave");
    assert(layoutInfo(table, "Input sync") == "Aligned");
    assert(layoutInfo(table, "Physical check") == "Not run");
    QFile exported(window.currentFilePath());
    assert(QFileInfo(exported).dir().dirName() == "xor2_demo_normal_graph_draw");
    assert(exported.open(QIODevice::ReadOnly));
    assert(exported.readAll().contains("#algorithm: normal_2ddwave\n"));
    assert(prior.open(QIODevice::ReadOnly) && prior.readAll() == original);
    QDirIterator waveforms(dir.path(), {"*.rst"}, QDir::Files, QDirIterator::Subdirectories);
    assert(!waveforms.hasNext());
}
