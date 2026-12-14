#include "ui/mainwindow/MainWindow.h"
#include "layout/LayoutPaths.h"

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>

namespace {
void runLayout(MainWindow &window, const QString &source, const LayoutOptions &options)
{
    auto *handler = window.layoutHandler();
    QEventLoop loop;
    bool finished = false;
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
        finished = true;
        loop.quit();
    });
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [](const QString &reason) {
        qFatal("GA layout failed: %s", qPrintable(reason));
    });
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    handler->runLayout(source, options);
    if (!finished) loop.exec();
    assert(finished);
}

QPoint readPair(const QString &text, const QString &pattern)
{
    const auto match = QRegularExpression(pattern).match(text);
    assert(match.hasMatch());
    return {match.captured(1).toInt(), match.captured(2).toInt()};
}

void checkBackground(MainWindow &window, const LayoutOptions &options, CLOCK_SCHEME scheme,
                     bool archivedExample = false)
{
    const auto *selection = window.clockSchemeGroup->checkedButton();
    assert(selection && selection->text() == options.clockScheme);
    auto *mapping = window.findChild<GateLevelMapping *>();
    assert(mapping && mapping->metadata.value("clock scheme") == options.clockScheme);
    const auto &metadata = mapping->metadata;
    auto *table = window.layoutInfoTable;
    int row = 0;
    while (row < table->rowCount() && table->item(row, 0)->text() != "Clock scheme") ++row;
    assert(row < table->rowCount() && table->item(row, 1)->text() == options.clockScheme);

    const auto size = readPair(metadata.value("layout area"), R"(width: (\d+), height: (\d+))");
    QPoint crop, offset;
    if (archivedExample) {
        crop = readPair(metadata.value("fixed clock template original origin"), R"(\((\d+),\s*(\d+)\))");
    } else {
        assert(metadata.value("grid mode") == (options.automaticGrid ? "Automatic" : "Manual"));
        crop = readPair(metadata.value("phase origin"), R"(top-left=\((\d+),(\d+)\))");
        offset = readPair(metadata.value("pattern offset"), R"(^(\d+),(\d+)$)");
        if (!options.automaticGrid) {
            assert(offset.isNull());
            assert(metadata.value("grid trials") == "1");
        }
    }
    GridChessboard board(scheme, {0, 0}, {4, 4});
    board.setPatternOffset(offset.x(), offset.y());

    // A mapped tile contains 5 x 5 cells on a 20-unit pitch. The first cell
    // is at (200, 200), so its clock background is centered at (240, 240).
    constexpr int cellOrigin = 200;
    constexpr int tileCenter = cellOrigin + 40;
    constexpr int pitch = 100;
    assert(window.scene->isClockGridVisible());
    const auto regions = window.scene->clockRegions();
    assert(!regions.isEmpty() && regions.size() == size.x() * size.y());
    QHash<QPoint, int> background;
    for (const auto &region : regions) {
        assert((region.x - tileCenter) % pitch == 0 && (region.y - tileCenter) % pitch == 0);
        const QPoint tile((region.x - tileCenter) / pitch, (region.y - tileCenter) / pitch);
        assert(!background.contains(tile));
        background.insert(tile, region.phase);
    }
    assert(background == mapping->coordPhaseMap);
    for (int y = 0; y < size.y(); ++y) {
        for (int x = 0; x < size.x(); ++x) {
            const int phase = board.getCoorPos_Phase(x + crop.x(), y + crop.y()) - 1;
            assert(background.value(QPoint(x, y), -1) == phase);
        }
    }

    int cells = 0;
    for (const auto &layer : window.scene->fastCellsByLayer()) {
        for (const auto &cell : layer) {
            const QPoint tile((cell.x - cellOrigin) / pitch, (cell.y - cellOrigin) / pitch);
            assert(background.value(tile, -1) == cell.phase);
            ++cells;
        }
    }
    assert(cells > 0);
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-clock-background-test");
    const auto source = dir.filePath("xor2.v");
    assert(argc == 5 && QFile::copy(QString::fromLocal8Bit(argv[1]), source));
    const QFileInfo bundled(QString::fromLocal8Bit(argv[1]));
    const auto toy = layoutOutputBase(bundled);
    const auto maj = layoutOutputBase(QFileInfo(bundled.dir().filePath("../MAJ/xor2.v")));
    assert(toy.absolutePath().endsWith("/runs/TOY"));
    assert(maj.absolutePath().endsWith("/runs/MAJ"));
    assert(layoutOutputBase(QFileInfo(source)).absolutePath() == dir.path());
    MainWindow window;
    window.disableStartupRestore();
    window.show();
    QAction *clockGrid = nullptr;
    for (auto *action : window.findChildren<QAction *>())
        if (action->text() == "Clock Grid") clockGrid = action;
    assert(clockGrid && clockGrid->isCheckable());
    LayoutOptions options;
    options.method = LayoutMethod::Heuristic;
    options.gridBudgetSeconds = 3;
    options.generations = 12;
    options.population = 32;
    const auto check = [&](const QString &label, CLOCK_SCHEME scheme) {
        options.clockScheme = label;
        clockGrid->setChecked(false);
        assert(!window.scene->isClockGridVisible());
        runLayout(window, source, options);
        assert(clockGrid->isChecked());
        checkBackground(window, options, scheme);
        const auto path = window.currentFilePath();
        assert(path.startsWith(dir.path()) && path.endsWith(".ifcn"));
        window.scene->clearPhaseRecord();
        assert(window.scene->clockRegions().isEmpty());
        assert(window.mapIfcnFile(path, false));
        checkBackground(window, options, scheme);

        // Legacy files can name a fixed scheme without supplying phase tiles.
        // Reconstruct the entire grid, including any crop and pattern offset.
        QFile packed(path);
        assert(packed.open(QIODevice::ReadOnly));
        const auto contents = packed.readAll();
        const auto marker = contents.indexOf("#phase map");
        assert(marker > 0);
        QFile legacy(dir.filePath("legacy.ifcn"));
        assert(legacy.open(QIODevice::WriteOnly));
        assert(legacy.write(contents.left(marker)) == marker);
        legacy.close();
        clockGrid->setChecked(false);
        assert(window.mapIfcnFile(legacy.fileName(), false));
        assert(clockGrid->isChecked());
        checkBackground(window, options, scheme);
    };
    // Reusing a single scene catches stale clocks left by the previous scheme.
    check("USE", CLOCK_SCHEME::USE);
    check("2DDWave", CLOCK_SCHEME::TDD);
    check("RES", CLOCK_SCHEME::RES);
    check("USE", CLOCK_SCHEME::USE);
    options.automaticGrid = false;
    options.width = 3;
    options.height = 5;
    check("USE", CLOCK_SCHEME::USE);
    const auto checkResult = [&](const char *path, const QString &label, CLOCK_SCHEME scheme) {
        options.clockScheme = label;
        clockGrid->setChecked(false);
        assert(window.mapIfcnFile(QString::fromLocal8Bit(path), false));
        assert(clockGrid->isChecked());
        checkBackground(window, options, scheme, true);
    };
    checkResult(argv[2], "USE", CLOCK_SCHEME::USE);
    checkResult(argv[3], "RES", CLOCK_SCHEME::RES);
    checkResult(argv[4], "2DDWave", CLOCK_SCHEME::TDD);
}
