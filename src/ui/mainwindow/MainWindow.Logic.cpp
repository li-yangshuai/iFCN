#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/DesignFile.h"
#include "ui/mainwindow/MainWindow.Constants.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/widgets/CircuitSchematicView.h"
#include "ui/widgets/EnergySettingsDialog.h"
#include "ui/widgets/EnergyResultsDialog.h"
#include <QCloseEvent>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QPdfWriter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QStatusBar>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QTextStream>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QThread>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <utility>

void MainWindow::initialDesign()
{
    /******** 初始化layer comboBox, 添加主层"Main Cell Layer" *********/
    layerComboBox->AddItem(QStringLiteral("Main Cell Layer"), true);

    // int idx = layerComboBox->GetNumRows() - 1;

    QVector<QGraphicsItem*> cells_layer;
    layers.push_back(cells_layer); 
    // layers[idx]->setZValue(idx);     //由layerComboBox的索引号决定
    // layers[idx]->setVisible(true);

    // scene->addItem(layers[idx]);
    //qDebug() << tr("layer:") << idx << tr(" zValue:") << layers[idx]->zValue();
    setDirty(true);
}

namespace {
constexpr qint64 backgroundReadThreshold = 8 * 1024 * 1024;

// File-open callers need the result synchronously. Keep repaints and timers
// running while the worker prepares a private model. Only the UI thread can
// install it, and only if the editor still exists after the nested event loop.
template<class Reader>
bool readLargeLayout(MainWindow *editor, bool showStatus, Reader read)
{
    QPointer<MainWindow> owner(editor);
    auto *progress = new QProgressDialog(MainWindow::tr("Loading saved layout"), QString(), 0, 0, editor);
    progress->setObjectName("layoutLoadProgress");
    progress->setWindowModality(Qt::ApplicationModal);
    progress->setWindowFlag(Qt::WindowCloseButtonHint, false);
    if (showStatus) progress->show();
    QEventLoop loop;
    const std::unique_ptr<QThread> worker(QThread::create(std::move(read)));
    QObject::connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit);
    worker->start();
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    worker->wait();
    if (!owner) return false;
    delete progress;
    return true;
}
}

bool MainWindow::loadFile(const QString &fileName, bool showStatusMessages)
{
    if (findChild<QProgressDialog *>("layoutLoadProgress", Qt::FindDirectChildrenOnly)) return false;
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (suffix == "ifcn" && shouldMapIfcnFile(fileName)) {
        return mapIfcnFile(fileName, showStatusMessages);
    }

    // Keep the current design and its analysis history until parsing succeeds.
    QByteArray digest;
    QCADesign design;
    bool loaded = false;
    const auto readLayout = [path = fileName, suffix, &digest, &design, &loaded] {
        if (suffix != "ifcn") digest = DesignFile::fileDigest(path);
        loaded = parse_design(path.toStdString(), design) && simon::size(design);
    };
    if (QFileInfo(fileName).size() >= backgroundReadThreshold) {
        if (!readLargeLayout(this, showStatusMessages, readLayout)) return false;
    } else {
        readLayout();
    }
    if (!loaded) {
        const auto message = tr("Could not read QCA layout %1").arg(fileName);
        printToStatusBar(message);
        if (showStatusMessages && !qEnvironmentVariableIntValue("IFCN_NONINTERACTIVE"))
            QMessageBox::warning(this, tr("Open"), message);
        return false;
    }
    QStringList layerNames;
    for (const auto &layer : design)
        layerNames.append(QString::fromStdString(simon::description(layer)));

    clearAnalysisResults();
    clearCircuitNodeHighlight();
    if (phaseCodecPreviewActive) slotCancelPhaseCodecEncoding();
    circuitSchematicView->clearCircuit();
    logicSchematicView->clearCircuit();
    sourcePreview = false;
    mappedLogic = {};
    circuitSchematicDock->setWindowTitle(tr("Circuit Structure"));
    if (circuitSchematicFloatWindow) circuitSchematicFloatWindow->setWindowTitle(tr("Circuit Structure"));
    clockSchemeGroup->setExclusive(false);
    for (auto *button : clockSchemeGroup->buttons()) button->setChecked(false);
    clockSchemeGroup->setExclusive(true);
    gateLevelMapping->resetForCellLayout(layerNames);
    beginSceneBatchUpdate();
    if (!scene->tryLoadFastCells(design)) {
        for (const auto &layer : design.layers) {
            for (std::size_t index = 0; index < layer.cells.size(); ++index) {
                const auto &cell = layer.cells[index];
                auto *item = new QCADCellItem(layer, index);
                item->setPos(cell.x, cell.y);
                item->setZValue(layer.index);
                scene->addItem(item);
                layers[layer.index].push_back(item);
            }
        }
    }

    loadLayoutAnnotations(fileName);
    refreshInputNames();
    layoutFileDigest = digest;
    setCurrentFile(fileName);
    QCADView::rememberDesign(fileName);
    customStatusBar->addMessage(tr("Loaded %1").arg(fileName));
    emit savedname(fileName);
    endSceneBatchUpdate(true);
    // setCurrentFile ran inside the batch, where dirty-state updates are deferred.
    setDirty(false);
    resetUndoHistory();
    refreshWorkspace();
    return true;
}

bool MainWindow::shouldMapIfcnFile(const QString &fileName) const
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return true;
    }

    QTextStream in(&file);
    for (int i = 0; i < 64 && !in.atEnd(); ++i) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty()) {
            continue;
        }
        if (line.startsWith(QStringLiteral("#circuit name:")) ||
            line.startsWith(QStringLiteral("#nodes info")) ||
            line.startsWith(QStringLiteral("#paths info")) ||
            line.startsWith(QStringLiteral("#phase map"))) {
            return true;
        }
        if (line.startsWith(QStringLiteral("[VERSION]")) ||
            line.startsWith(QStringLiteral("[TYPE:")) ||
            line.startsWith(QStringLiteral("qcadesigner_version="))) {
            return false;
        }
        break;
    }

    return true;
}

bool MainWindow::mapIfcnFile(const QString &fileName,
                             bool showStatusMessage, GateLevelMapping *prepared)
{
    // Manually reopening a large IFCN file should remain as responsive as
    // loading an optimizer result, which already arrives prepared.
    std::unique_ptr<GateLevelMapping> candidate;
    if (!prepared) {
        if (findChild<QProgressDialog *>("layoutLoadProgress", Qt::FindDirectChildrenOnly)) return false;
        if (QFileInfo(fileName).size() >= backgroundReadThreshold) {
            const auto read = [path = fileName, gui = thread(), &candidate] {
                candidate = std::make_unique<GateLevelMapping>();
                candidate->prepareFile(path);
                candidate->moveToThread(gui);
            };
            if (!readLargeLayout(this, showStatusMessage, read)) return false;
            if (!candidate->preparationError().isEmpty()) {
                printToStatusBar(candidate->preparationError());
                if (showStatusMessage && !qEnvironmentVariableIntValue("IFCN_NONINTERACTIVE"))
                    QMessageBox::warning(this, tr("Open"), candidate->preparationError());
                return false;
            }
            prepared = candidate.get();
        }
    }
    clearCircuitNodeHighlight();
    const bool loaded = prepared
        ? prepared->currentMappingFilePath == fileName && gateLevelMapping->installPrepared(*prepared, showStatusMessage)
        : gateLevelMapping->parseGateLevelMappingFile(fileName, showStatusMessage);
    if (!loaded) {
        return false;
    }
    clearAnalysisResults();
    // The IFCN file already stores this mapping. Keep it as the clean undo
    // baseline so closing an untouched result never opens a save dialog.
    setCurrentFile(fileName);
    QCADView::rememberDesign(fileName);
    resetUndoHistory();
    if (showStatusMessage) {
        customStatusBar->addMessage(tr("Mapped %1").arg(fileName));
    }
    emit savedname(fileName);
    return true;
}

bool MainWindow::exportCellLevelLayout(const QString &outputPath)
{
    return saveCellLevelLayoutGraphic(outputPath);
}

namespace {
// Store stable identifiers in optional comments after the QCADesigner document.
// A bare nine-cell cross cannot distinguish a majority gate from a fanout.
using qca_tile::Kind;
const QMap<QString, Kind> tileKinds{
    {"WIRE", Kind::Wire}, {"TURN", Kind::Bend}, {"FAN2", Kind::Fork}, {"INV", Kind::Not},
    {"AND", Kind::And}, {"OR", Kind::Or}, {"MAJ", Kind::Maj}, {"IN", Kind::Input},
    {"OUT", Kind::Output}, {"FAN3", Kind::Fan3}};
}

void MainWindow::loadLayoutAnnotations(const QString &fileName)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }

    // iFCN comments follow the QCADesigner document. Find its closing line
    // from the end so a large layout does not decode millions of cell lines
    // a second time. Overlap chunks in case the marker crosses a boundary.
    const QByteArray marker("\n[#TYPE:DESIGN]");
    constexpr qint64 chunkSize = 1024 * 1024;
    for (qint64 offset = file.size(); offset > 0;) {
        offset = qMax<qint64>(0, offset - chunkSize);
        if (!file.seek(offset)) return;
        if (offset == 0) break;
        const auto index = file.read(chunkSize + marker.size()).lastIndexOf(marker);
        if (index >= 0) {
            if (!file.seek(offset + index)) return;
            break;
        }
    }

    QVector<QCADScene::ClockRegionRecord> regions;
    QTextStream in(&file);
    const QRegularExpression regionPattern(
        QStringLiteral("^#IFCN_CLOCK_REGION\\s+x=(-?\\d+)\\s+y=(-?\\d+)\\s+phase=(-?\\d+)\\s*$"));
    const QRegularExpression tilePattern(QStringLiteral(
        R"(^#IFCN_TILE layer=(\d+) x=(-?\d+) y=(-?\d+) kind=([A-Z0-9]+) turns=([0-3]) mirror=([01]) pins=([01])$)"));
    qca_tile::Declarations declarations;

    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (!line.startsWith(QStringLiteral("#IFCN_"))) continue;
        if (line.startsWith(QStringLiteral("#IFCN_TILE "))) {
            const auto m = tilePattern.match(line);
            if (!m.hasMatch()) continue;
            bool layerOk, xOk, yOk;
            const int layer = m.captured(1).toInt(&layerOk);
            const int x = m.captured(2).toInt(&xOk), y = m.captured(3).toInt(&yOk);
            const auto kind = tileKinds.constFind(m.captured(4));
            if (layerOk && xOk && yOk && layer < layers.size() && kind != tileKinds.cend())
                declarations.insert({layer, x, y}, {*kind, m.captured(5).toInt(),
                                                     m.captured(6) == "1", m.captured(7) == "1"});
            continue;
        }
        const QRegularExpressionMatch match = regionPattern.match(line);
        if (!match.hasMatch()) {
            continue;
        }

        QCADScene::ClockRegionRecord record;
        record.x = match.captured(1).toInt();
        record.y = match.captured(2).toInt();
        const int phase = match.captured(3).toInt();
        record.phase = phase < 0 ? -1 : qBound(0, phase, 3);
        regions.push_back(record);
    }

    if (!regions.isEmpty()) {
        scene->restoreClockRegions(regions);
    }

    // Third-party editors can retain comments after changing the actual cells.
    // Reject stale declarations before they can enter the document's history.
    if (!declarations.isEmpty()) {
        if (scene->usesFastCells()) scene->transferTiles(declarations, {});
        else scene->declaredTiles = scene->matchingTiles(scene->items(), declarations);
    }
}

void MainWindow::writeLayoutAnnotations(QTextStream &out) const
{
    if (scene == nullptr) {
        return;
    }
    const auto &declarations = scene->declaredTiles;
    for (auto it = declarations.cbegin(); it != declarations.cend(); ++it) {
        const auto &[layer, x, y] = it.key();
        const auto &tile = it.value();
        out << "#IFCN_TILE layer=" << layer << " x=" << x << " y=" << y
            << " kind=" << tileKinds.key(tile.kind) << " turns=" << tile.turns
            << " mirror=" << int(tile.mirror) << " pins=" << int(tile.pins) << "\n";
    }
    const QVector<QCADScene::ClockRegionRecord> regions = scene->clockRegions();
    if (regions.isEmpty()) {
        return;
    }

    out << "#IFCN_CLOCK_SCHEME_BEGIN\n";
    for (const QCADScene::ClockRegionRecord &region : regions) {
        out << "#IFCN_CLOCK_REGION x=" << region.x
            << " y=" << region.y
            << " phase=" << region.phase << "\n";
    }
    out << "#IFCN_CLOCK_SCHEME_END\n";
}

void MainWindow::writeQcaDesign(QTextStream &out) const
{
    out.setRealNumberPrecision(std::numeric_limits<double>::max_digits10);
    /*********文本保存************/
    //version信息
    out << "[VERSION]\n";
    out << "qcadesigner_version=2.000000\n";
    out << "[#VERSION]\n";

    //design信息
    out << "[TYPE:DESIGN]\n";

    //drawing layer
    out << "[TYPE:QCADLayer]\n";
    out << "type=3\n";
    out << "status=1\n";
    out << "pszDescription=Drawing Layer\n";
    out << "[#TYPE:QCADLayer]\n";

    //substrate
    out << "[TYPE:QCADLayer]\n";
    out << "type=0\n";
    out << "status=1\n";
    out << "pszDescription=Substrate\n";
    out << "[TYPE:QCADSubstrate]\n";
    out << "[TYPE:QCADStretchyObject]\n";
    out << "[TYPE:QCADDesignObject]\n";
    out << "x=3000.000000\n";
    out << "y=1500.000000\n";
    out << "bSelected=FALSE\n";
    out << "clr.red=65535\n";
    out << "clr.green=65535\n";
    out << "clr.blue=65535\n";
    out << "bounding_box.xWorld=0.000000\n";
    out << "bounding_box.yWorld=0.000000\n";
    out << "bounding_box.cxWorld=6000.000000\n";
    out << "bounding_box.cyWorld=3000.000000\n";
    out << "[#TYPE:QCADDesignObject]\n";
    out << "[#TYPE:QCADStretchyObject]\n";
    out << "grid_spacing=20.000000\n";
    out << "[#TYPE:QCADSubstrate]\n";
    out << "[#TYPE:QCADLayer]\n";
    //cell layers
    const bool useFastCells = scene->hasFastRender();
    const auto &fastCellsByLayer = scene->fastCellsByLayer();
    auto writeCellColor = [&out](FCNCellFunction function, int phase) {
        switch(function) {
            case FCNCellFunction::INPUT :
                out << "clr.red=0\n";
                out << "clr.green=0\n";
                out << "clr.blue=65535\n";
                break;
            case FCNCellFunction::OUTPUT :
                out << "clr.red=65535\n";
                out << "clr.green=65535\n";
                out << "clr.blue=0\n";
                break;
            case FCNCellFunction::FIXED :
                out << "clr.red=65535\n";
                out << "clr.green=32768\n";
                out << "clr.blue=0\n";
                break;
            default:
                switch (phase) {
                    case 0:
                        out << "clr.red=0\n";
                        out << "clr.green=65535\n";
                        out << "clr.blue=0\n";
                        break;
                    case 1:
                        out << "clr.red=65535\n";
                        out << "clr.green=0\n";
                        out << "clr.blue=65535\n";
                        break;
                    case 2:
                        out << "clr.red=0\n";
                        out << "clr.green=65535\n";
                        out << "clr.blue=65535\n";
                        break;
                    case 3:
                        out << "clr.red=65535\n";
                        out << "clr.green=65535\n";
                        out << "clr.blue=65535\n";
                        break;
                    default:
                        out << "clr.red=0\n";
                        out << "clr.green=0\n";
                        out << "clr.blue=0\n";
                        break;
                }
        }
    };
    auto writeCellData = [&](double x, double y, double width, double height, FCNCellFunction function,
                             QCACellMode mode, int phase, const QString &name,
                             double dotDiameter, const std::array<simon::QCADot, 4> &dots, QPointF labelShift) {
        out << "[TYPE:QCADCell]\n";
        out << "[TYPE:QCADDesignObject]\n";
        out << "x=" << x << "\n";
        out << "y=" << y << "\n";
        out << "bSelected=FALSE\n";
        writeCellColor(function, phase);
        out << "bounding_box.xWorld=" << x - 10 << "\n";
        out << "bounding_box.yWorld=" << y - 10 << "\n";
        out << "bounding_box.cxWorld=20\n";
        out << "bounding_box.cyWorld=20\n";
        out << "[#TYPE:QCADDesignObject]\n";

        out << "cell_options.cxCell=" << width << "\n";
        out << "cell_options.cyCell=" << height << "\n";
        out << "cell_options.dot_diameter=" << dotDiameter << "\n";
        out << "cell_options.clock=" << phase << "\n";
        switch (mode)
        {
        case QCACellMode::VERTICAL:
            out << "cell_options.mode=QCAD_CELL_MODE_VERTICAL\n";
            break;
        case QCACellMode::CLUSTER:
            out << "cell_options.mode=QCAD_CELL_MODE_CLUSTER\n";
            break;
        case QCACellMode::CROSSOVER:
            out << "cell_options.mode=QCAD_CELL_MODE_CROSSOVER\n";
            break;
        default:
            out << "cell_options.mode=QCAD_CELL_MODE_NORMAL\n";
            break;
        }
        switch(function) {
            case FCNCellFunction::NORMAL:
                out << "cell_function=QCAD_CELL_NORMAL\n";
                break;
            case FCNCellFunction::INPUT:
                out << "cell_function=QCAD_CELL_INPUT\n";
                break;
            case FCNCellFunction::OUTPUT:
                out << "cell_function=QCAD_CELL_OUTPUT\n";
                break;
            case FCNCellFunction::FIXED:
                out << "cell_function=QCAD_CELL_FIXED\n";
                break;
            case FCNCellFunction::LAST_FUNCTION:
                out << "cell_function=QCAD_CELL_LAST_FUNCTION\n";
                break;
            default:
                out << "cell_function=QCAD_CELL_NORMAL\n";
                break;
        }
        out << "number_of_dots=4\n";

        for (const auto &dot : dots) {
            out << "[TYPE:CELL_DOT]\n";
            out << "x=" << x + dot.x << "\n";
            out << "y=" << y + dot.y << "\n";
            out << "diameter=" << dot.diameter << "\n";
            out << "charge=" << dot.charge << "\n";
            out << "spin=" << dot.spin << "\n";
            out << "potential=" << dot.potential << "\n";
            out << "[#TYPE:CELL_DOT]\n";
        }

        if (!name.isEmpty())
        {
            out << "[TYPE:QCADLabel]\n";
            out << "[TYPE:QCADStretchyObject]\n";
            out << "[TYPE:QCADDesignObject]\n";
            // Translate the QCA label center and its box together. A zero
            // shift preserves the original QCADesigner anchor.
            const QPointF label = QPointF(x, y) + QCADCellItem::qcaLabelOrigin() + labelShift;
            out << "x=" << label.x() << "\n";
            out << "y=" << label.y() << "\n";
            out << "bSelected=FALSE\n";
            writeCellColor(function, phase);
            out << "bounding_box.xWorld=" << label.x() - 10 << "\n";
            out << "bounding_box.yWorld=" << label.y() - 11 << "\n";
            out << "bounding_box.cxWorld=20\n";
            out << "bounding_box.cyWorld=22\n";
            out << "[#TYPE:QCADDesignObject]\n";
            out << "[#TYPE:QCADStretchyObject]\n";
            out << "psz=" << name << "\n";
            out << "[#TYPE:QCADLabel]\n";
        }

        out << "[#TYPE:QCADCell]\n";
    };
    int layer_n = layers.size();
    for(int i = 0; i < layer_n; ++i)
    {
        out << "[TYPE:QCADLayer]\n";
        out << "type=1\n";
        out << "status=0\n";
        const auto *layer = layerComboBox->GetItem(i);
        out << "pszDescription=" << (layer ? layer->text() : QStringLiteral("Layer %1").arg(i)) << "\n";

        if (useFastCells && i < fastCellsByLayer.size())
        {
            for (const auto &cell : fastCellsByLayer[i])
            {
                const auto center = cell.center();
                if (cell.details && cell.details->importedCell) {
                    const auto &model = *cell.details->importedCell;
                    writeCellData(center.x(), center.y(), model.width, model.height,
                                  model.function, model.cellMode, cell.phase, cell.name,
                                  model.dot_diameter, model.dots, cell.labelShift());
                    continue;
                }
                FCNCellFunction function = FCNCellFunction::NORMAL;
                QCACellMode mode = QCACellMode::NORMAL;
                switch (cell.type) {
                    case CellType::InputCell:
                        function = FCNCellFunction::INPUT;
                        break;
                    case CellType::OutputCell:
                        function = FCNCellFunction::OUTPUT;
                        break;
                    case CellType::FixedCell_0:
                    case CellType::FixedCell_1:
                        function = FCNCellFunction::FIXED;
                        break;
                    case CellType::VerticalCell:
                        mode = QCACellMode::VERTICAL;
                        break;
                    case CellType::CrossoverCell:
                        mode = QCACellMode::CROSSOVER;
                        break;
                    default:
                        break;
                }
                QString name = cell.name;
                auto dots = simon::default_dot_offsets();
                if (function == FCNCellFunction::FIXED) {
                    const bool high = cell.type == CellType::FixedCell_1;
                    name = high ? QStringLiteral("1.00") : QStringLiteral("-1.00");
                    const auto charges = simon::polarization_charges(high ? 1.0 : -1.0);
                    for (std::size_t j = 0; j < dots.size(); ++j)
                        dots[j].charge = charges[j];
                }
                writeCellData(center.x(), center.y(), 18.0, 18.0, function, mode, cell.phase, name,
                              dots.front().diameter, dots, cell.labelShift());
            }
        }
        else
        {
            const auto &itemGroup = layers[i];
            for(QGraphicsItem *item: itemGroup)
            {
                const QCADCellItem *cell = static_cast<QCADCellItem *>(item);
                writeCellData(
                    simon::x(*cell),
                    simon::y(*cell),
                    simon::width(*cell),
                    simon::height(*cell),
                    simon::function(*cell),
                    simon::cellMode(*cell),
                    simon::timezone(*cell),
                    QString::fromStdString(simon::name(*cell)), cell->dot_diameter, cell->dots, cell->labelShift()
                );
            }
        }

        out << "[#TYPE:QCADLayer]\n";
    }
    //添加 bus layout

    out << "[#TYPE:DESIGN]\n";
    writeLayoutAnnotations(out);
}

bool MainWindow::saveFile(const QString &fileName, bool updateCurrentFile, bool showStatus)
{
    QSaveFile file(fileName);
    const QFileInfo target(fileName);
    if ((target.exists() && !target.isFile()) || !file.open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, tr("Save Failed"), tr("Could not write to %1.\n%2")
            .arg(QDir::toNativeSeparators(fileName), file.errorString()));
        return false;
    }

    QTextStream out(&file);
    writeQcaDesign(out);
    out.flush();
    if (out.status() != QTextStream::Ok || !file.commit()) {
        QMessageBox::warning(this, tr("Save Failed"), tr("Could not finish writing %1.\n%2")
            .arg(QDir::toNativeSeparators(fileName), file.errorString()));
        return false;
    }
    if (updateCurrentFile) {
        layoutFileDigest = DesignFile::fileDigest(fileName);
        const bool preserveIoPreview = ioContractionPreviewActive;
        preserveIoContractionPreviewOnSetCurrentFile = preserveIoPreview;
        setCurrentFile(fileName);
        QCADView::rememberDesign(fileName);
        if (tabHost) tabHost->updateTabTitle(this, fileName);
        preserveIoContractionPreviewOnSetCurrentFile = false;
        if (preserveIoPreview) {
            // The optimized view is now backed by its new QCA file, while the
            // pre-contraction source snapshot remains available to the toggle.
            ioContractionRequiresSaveAs = false;
        }
    }
    if (showStatus) {
        customStatusBar->addMessage(tr("Saved successfully"));
    }
    return true;
}

void MainWindow::closeEvent(QCloseEvent *event) {
    // 调用保存文件的操作
    if (maybeSave()) {
        verilogHandler->cancelLarge2DDWave();
        QSettings settings;
        // 保存窗口的设置
        settings.setValue(kMostRecentFile, windowFilePath());

        event->accept();  // 允许窗口关闭
    } else {
        event->ignore();  // 如果取消了保存，则忽略窗口关闭事件
    }
}
bool MainWindow::hasModifiedVectors() const
{
    return vectorEditor && vectorEditor->isWindowModified();
}

bool MainWindow::maybeSave()
{
    if (hasModifiedVectors() && !vectorEditor->maybeSave()) return false;
    // The editor is a child of the tab stack. Attach the confirmation to
    // its actual window so the window manager can keep it above that window.
    const auto confirm = [this](const QString &title, const QString &question, const QString &path) {
        QMessageBox prompt(QMessageBox::Warning, title, question,
                           QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, window());
        prompt.setWindowModality(Qt::WindowModal);
        prompt.setDefaultButton(QMessageBox::Save);
        prompt.setEscapeButton(QMessageBox::Cancel);
        if (!path.isEmpty()) prompt.setInformativeText(QFileInfo(path).fileName());
        prompt.exec();
        return prompt.standardButton(prompt.clickedButton());
    };
    if (verilogSourceEditor && verilogSourceEditor->document()->isModified()) {
        const auto choice = confirm(tr("Unsaved Verilog"), tr("Save changes to the Verilog source?"),
                                    verilogSourceFilePath);
        if (choice == QMessageBox::Save) {
            if (!saveVerilogSource(true)) return false;
        } else if (choice != QMessageBox::Discard) return false;
    }
    if (!isWindowModified()) return true;
    const auto choice = confirm(tr("Unsaved Changes"), tr("Save changes to this design?"), curFile);
    if (choice == QMessageBox::Save) return saveLayout();
    return choice == QMessageBox::Discard;
}

void MainWindow::setCurrentFile(const QString &fileName)
{
    curFile = fileName;
    if (vectorEditor) vectorEditor->setDesignName(QFileInfo(fileName).fileName());
    if (!preserveIoContractionPreviewOnSetCurrentFile) {
        clearIoContractionPreviewState();
    }
    setDirty(false);

    QString shownName = curFile;
    if(curFile.isEmpty())
        shownName = "Unnamed";
    //setWindowFilePath(shownName);
    setWindowTitle(tr("%1[*] - iFCN").arg(shownName));
}

QString MainWindow::defaultQcaSavePath() const
{
    if (ioContractionRequiresSaveAs) {
        const QString sourcePath = !ioContractionSourceFilePath.isEmpty()
            ? ioContractionSourceFilePath : curFile;
        if (sourcePath.isEmpty() || sourcePath == tr("Unnamed")) {
            return QStringLiteral("io_optimized.qca");
        }
        const QFileInfo sourceInfo(sourcePath);
        return sourceInfo.dir().filePath(sourceInfo.completeBaseName() +
                                         QStringLiteral("_io_optimized.qca"));
    }

    if (curFile.isEmpty() || curFile == tr("Unnamed")) {
        return ".";
    }

    const QFileInfo info(curFile);
    if (info.suffix().compare(QStringLiteral("ifcn"), Qt::CaseInsensitive) == 0) {
        return info.dir().filePath(info.completeBaseName() + ".qca");
    }

    return curFile;
}

void MainWindow::openLayoutFilePath(const QString &fileName)
{
    if (fileName.isEmpty()) {
        return;
    }

    if (tabHost) {
        tabHost->openFileInNewTab(fileName);
        return;
    }

    if (DesignFile::isMolecular(fileName)) {
        auto *host = new TabbedMainWindow;
        host->setAttribute(Qt::WA_DeleteOnClose);
        host->openMolecularTab(fileName);
        host->show();
        return;
    }
    if (DesignFile::isVerilog(fileName)) {
        const auto source = DesignFile::readVerilog(this, fileName);
        if (!source) {
            return;
        }
        auto *editor = new MainWindow;
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->disableStartupRestore();
        editor->setVerilogSourceContent(*source, QFileInfo(fileName).absoluteFilePath());
        editor->show();
        return;
    }

    // A tiled layout can have no ordinary graphics items at all. Reuse only
    // a blank editor. Existing documents keep their own window and history.
    if (curFile.isEmpty() && !isWindowModified() && !hasModifiedVectors() &&
        !verilogSourceEditor->document()->isModified() && !currentCanvasHasItemsOrData()) {
        loadFile(fileName);
        return;
    }

    MainWindow *newMainWindow = new MainWindow;
    newMainWindow->disableStartupRestore();
    newMainWindow->setAttribute(Qt::WA_DeleteOnClose);
    if (newMainWindow->loadFile(fileName))
        newMainWindow->show();
    else
        delete newMainWindow;
}

void MainWindow::slotNew()
{
    if (tabHost) {
        tabHost->openNewTab();
        return;
    }
    MainWindow *newMainWindow = new MainWindow;
    newMainWindow->show();
}

void MainWindow::slotOpen()
{
    const QString fileName = DesignFile::chooseDesign(this);
    if (fileName.isEmpty()) {
        return;
    }

    openLayoutFilePath(fileName);
}

bool MainWindow::saveVerilogSource(bool saveAs)
{
    QString path = verilogSourceFilePath;
    // A layout run keeps a private source snapshot. Never silently replace it.
    const QFileInfo source(path);
    const bool snapshot = source.fileName().endsWith("_source.v", Qt::CaseInsensitive)
        && (source.dir().dirName().startsWith("run-") || source.dir().dirName().endsWith("_source_generate"));
    if (saveAs || snapshot || !DesignFile::isVerilog(path)) {
        QFileDialog dialog(this, tr("Save Verilog Source"), snapshot ? QString() : path,
                           tr("Verilog files (*.v *.sv);;All files (*)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("v"));
        if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return false;
        path = dialog.selectedFiles().first();
        if (!DesignFile::isVerilog(path)) {
            QMessageBox::warning(this, tr("Save Failed"), tr("Cannot write %1").arg(path));
            return false;
        }
    } else if (!DesignFile::confirmSave(this, path, verilogFileDigest)) {
        return false;
    }
    const auto content = verilogSourceContent().toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) {
        QMessageBox::warning(this, tr("Save Failed"), tr("Could not write to %1.\n%2")
            .arg(QDir::toNativeSeparators(path), file.errorString()));
        return false;
    }
    // Save As changes the owner of future layouts without editing the text.
    // Invalidate old goals and any load still in flight only after commit.
    if (verilogSourceFilePath != path) verilogHandler->clearWaveChoices();
    verilogSourceFilePath = path;
    verilogFileDigest = QCryptographicHash::hash(content, QCryptographicHash::Sha256);
    QCADView::rememberDesign(path);
    verilogSourceEditor->document()->setModified(false);
    const auto title = tr("Verilog Source - %1").arg(QFileInfo(path).fileName());
    verilogSourceDock->setWindowTitle(title);
    if (verilogSourceFloatWindow) verilogSourceFloatWindow->setWindowTitle(title);
    if (tabHost && curFile.isEmpty() && !isWindowModified()) tabHost->updateTabTitle(this, path);
    customStatusBar->addMessage(tr("Saved successfully"));
    return true;
}

bool MainWindow::slotSave()
{
    if (verilogSourceEditor->document()->isModified() &&
        (editingSource() || !isWindowModified()))
        return saveVerilogSource(false);
    return saveLayout();
}

bool MainWindow::slotSaveAs()
{
    if ((editingSource() || (curFile.isEmpty() && !isWindowModified() && !currentCanvasHasItemsOrData())) &&
        (!verilogSourceFilePath.isEmpty() || !verilogSourceEditor->document()->isEmpty() ||
         verilogSourceEditor->document()->isModified()))
        return saveVerilogSource(true);
    return saveLayout(true);
}

bool MainWindow::saveLayout(bool saveAs)
{
    if (isGatePreview()) {
        printToStatusBar(tr("Only the gate-level preview is available for this large layout. Individual cells are not loaded."));
        return false;
    }
    if (!saveAs && !ioContractionRequiresSaveAs && !curFile.isEmpty() &&
        curFile != tr("Unnamed") && !curFile.endsWith(".ifcn", Qt::CaseInsensitive))
        return DesignFile::confirmSave(this, curFile, layoutFileDigest) && saveFile(curFile);

    QString fileName;
    while (true) {
        fileName = QFileDialog::getSaveFileName(
            this, tr("Save As"), defaultQcaSavePath(),
            tr("QCA files (*.qca);;All file (*)"));
        if(fileName.isEmpty())
            return false;
        const bool appendSuffix = !fileName.endsWith(".qca", Qt::CaseInsensitive);
        if (appendSuffix)
            fileName += ".qca";

        if ((!ioContractionPreviewActive && !ioContractionRequiresSaveAs) ||
            ioContractionSourceFilePath.isEmpty() ||
            QFileInfo(fileName) != QFileInfo(ioContractionSourceFilePath)) {
            if (appendSuffix && !DesignFile::confirmReplacement(this, fileName)) return false;
            break;
        }
        QMessageBox::warning(
            this,
            tr("Save IO-optimized layout"),
            tr("The IO-optimized layout must be saved as a new .qca file; the source layout will not be overwritten."));
    }
    
    if (!saveFile(fileName)) return false;
    emit savedname(fileName);
    return true;
}
        
void MainWindow::slotAddLayer()
{
    if (isBatchUpdating || restoringSnapshot || ioContractionPreviewActive) return;
    const int index = layers.size();
    int number = index;
    QString name;
    do {
        name = tr("New Layer %1").arg(number++);
    } while (layerComboBox->findText(name) >= 0);

    layers.push_back(QVector<QGraphicsItem *>());
    layerComboBox->AddItem(name, true);
    layerComboBox->setCurrentIndex(index);
    if (scene->usesFastCells()) {
        auto records = scene->fastCellsByLayer();
        if (records.size() < index) records.resize(index);
        records.insert(index, QVector<QCADScene::FastCellRecord>());
        scene->replaceFastCells(records);
    }
    scene->setFastLayerVisible(index, true);
    view->setFocus();
    setDirty(true);
    pushUndoSnapshot();
}

void MainWindow::slotAddLayer(std::string layerName)
{
    layerComboBox->AddItem(QString::fromStdString(layerName), true); 
    QVector<QGraphicsItem*> cells_layer;
    layers.push_back(cells_layer); 
    setDirty(true);
}

void MainWindow::slotDeleteLayer()
{
    const int index = layerComboBox->currentIndex();
    if (isBatchUpdating || restoringSnapshot || ioContractionPreviewActive ||
        layers.size() <= 1 || index < 0 || index >= layers.size()) return;

    qDeleteAll(layers.takeAt(index));
    qca_tile::Declarations remaining;
    for (auto it = scene->declaredTiles.cbegin(); it != scene->declaredTiles.cend(); ++it) {
        const auto &[layer, x, y] = it.key();
        if (layer != index) remaining.insert({layer > index ? layer - 1 : layer, x, y}, it.value());
    }
    scene->declaredTiles.swap(remaining);
    layerComboBox->RemoveItem(index);
    updateLayerAndCellZValue();
    if (scene->usesFastCells()) {
        auto records = scene->fastCellsByLayer();
        if (index < records.size()) records.removeAt(index);
        scene->replaceFastCells(records);
    }
    // Visibility follows each surviving layer, including hand-placed cells.
    for (int i = index; i < layers.size(); ++i)
        scene->setFastLayerVisible(i, layerComboBox->GetItemInfo(i).visibleChecked);
    refreshInputNames();
    view->setFocus();
    setDirty(true);
    pushUndoSnapshot();
}

void MainWindow::slotCaptureFullWindow()
{
    const QPixmap screenshot = grab();
    QString fileName = QFileDialog::getSaveFileName(this, tr("Save Screenshot"),
                                                    QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") + ".png",
                                                    tr("Images (*.png *.xpm *.jpg *.pdf)"));
    if (fileName.isEmpty()) return;
    if (QFileInfo(fileName).suffix().isEmpty()) {
        fileName += ".png";
        if (!DesignFile::confirmReplacement(this, fileName)) return;
    }

    QSaveFile output(fileName);
    const auto writeScreenshot = [&] {
        if (screenshot.isNull() || !output.open(QIODevice::WriteOnly)) return false;
        const auto format = QFileInfo(fileName).suffix().toLower().toLatin1();
        if (format != "pdf") return screenshot.save(&output, format.constData());

        QPdfWriter pdf(&output);
        pdf.setResolution(72);
        pdf.setPageSize(QPageSize(QSizeF(screenshot.size()) / screenshot.devicePixelRatio(), QPageSize::Point));
        pdf.setPageMargins(QMarginsF());
        QPainter painter(&pdf);
        if (!painter.isActive()) return false;
        painter.drawPixmap(0, 0, pdf.width(), pdf.height(), screenshot);
        return painter.end();
    };
    const auto path = QDir::toNativeSeparators(fileName);
    if (!writeScreenshot() || !output.commit()) {
        const auto message = tr("Could not save the image to %1.").arg(path);
        printToStatusBar(message);
        if (!qEnvironmentVariableIntValue("IFCN_NONINTERACTIVE"))
            QMessageBox::warning(this, tr("Save Screenshot"), message);
        return;
    }
    printToStatusBar(tr("Saved %1").arg(path));
}

void MainWindow::updateAnalysisMenus()
{
    const auto update = [](const AnalysisHistory &history, QAction *action, const QString &tip) {
        const bool hasResults = !history.results.isEmpty();
        const bool stale = hasResults && !history.results.first().warning->isHidden();
        action->setEnabled(hasResults);
        action->setToolTip(stale ? tr("Layout modified. Results may be outdated.") : tip);
        action->setStatusTip(action->toolTip());
        history.menu->menuAction()->setVisible(hasResults);
        history.runAgain->setVisible(hasResults);
    };
    update(waveformHistory, showSimulationResultsAction, tr("Show the last successful simulation for this tab"));
    update(energyHistory, showEnergyResultsAction, tr("Show the last successful energy analysis for this tab"));
}

void MainWindow::setAnalysisBusy(bool busy)
{
    if (vectorEditor) vectorEditor->setBusy(busy);
    for (auto *action : {startBistableSimAction, startAcceleratedBistableSimAction,
                         starBistableSimWithSelectiveAction, startCoherenceSimAction,
                         startAcceleratedCoherenceSimAction, startCoherenceSimWithSelectiveAction,
                         energyAnalysisAction, simulationSettingsAction})
        action->setEnabled(!busy);
    for (auto *history : {&waveformHistory, &energyHistory}) {
        history->runAgain->setEnabled(!busy);
        for (const auto &entry : history->results) entry.rerun->setEnabled(!busy);
    }
}

void MainWindow::analysisDesignChanged()
{
    // A result belongs to the snapshot taken at launch, including edits made
    // while a worker was running. Saving a file alone never invalidates it.
    analysisSnapshotStale = true;
    bool changed = false;
    for (auto *history : {&waveformHistory, &energyHistory}) {
        for (const auto &entry : history->results) {
            if (!entry.warning->isHidden()) continue;
            entry.window->findChild<QLabel *>("analysisCaption")->hide();
            for (auto *warning : entry.window->findChildren<QLabel *>("analysisWarning"))
                warning->show();
            changed = true;
        }
    }
    if (changed) updateAnalysisMenus();
}

void MainWindow::clearAnalysisResults()
{
    // A successful P&R operation can remap the current source in place.
    if (!layoutPreviewActive) emit documentReplaced();
    // A remap in this tab can preserve the stimuli for the same named pins.
    // Require review even if all names match the previous circuit.
    if (vectorEditor) vectorEditor->requireReview();
    // Ignore the previous document's worker even if it finishes after a reload.
    analysisForCurrentDesign = false;
    for (auto *history : {&waveformHistory, &energyHistory}) {
        history->menu->clear();
        for (const auto &entry : history->results) {
            entry.window->hide();
            entry.window->deleteLater();
        }
        history->results.clear();
    }
    updateAnalysisMenus();
}

void MainWindow::addAnalysisResult(AnalysisHistory &history, QWidget *window,
                                   QVBoxLayout *layout, QAction *engine)
{
    const auto caption = QTime::currentTime().toString("HH:mm:ss") + "  ·  " + analysisTitle;
    window->setWindowTitle(window->windowTitle() + "  ·  " + caption);
    auto *bar = new QWidget(window);
    bar->setObjectName("analysisRun");
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(8, 3, 8, 3);
    auto *name = new QLabel(caption);
    name->setObjectName("analysisCaption");
    name->setVisible(!analysisSnapshotStale);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    name->setToolTip(caption);
    row->addWidget(name, 1);
    auto *warning = new QLabel(tr("Layout modified. Results may be outdated."));
    warning->setObjectName("analysisWarning");
    warning->setToolTip(caption);
    warning->setWordWrap(true);
    warning->setVisible(analysisSnapshotStale);
    row->addWidget(warning, 1);
    auto *rerun = new QAction(engine == energyAnalysisAction ? tr("Analyze Again…") : tr("Simulate Again"), window);
    rerun->setToolTip(engine == energyAnalysisAction
        ? tr("Review these settings before analyzing the current layout")
        : tr("Run this simulation method on the current layout"));
    rerun->setObjectName("rerunAnalysis");
    if (engine == energyAnalysisAction) {
        connect(rerun, &QAction::triggered, this, [this, options = energySettings] {
            configureEnergyAnalysis(options);
        });
    } else {
        connect(rerun, &QAction::triggered, engine, &QAction::trigger);
    }
    auto *button = new QToolButton(bar);
    button->setDefaultAction(rerun);
    row->addWidget(button);
    if (auto *viewer = qobject_cast<WaveformWindow *>(window))
        viewer->setRunBar(bar);
    else
        layout->insertWidget(0, bar);

    // Retain a bounded set of real views, including cursor positions and zoom.
    // Each window is owned by this tab. Closing it hides the view until reopened.
    constexpr int retainedRuns = 3;
    if (!history.results.isEmpty()) history.results.first().window->hide();
    if (history.results.size() == retainedRuns) {
        auto *oldest = history.results.takeLast().window;
        oldest->hide();
        oldest->deleteLater();
        delete history.menu->actions().last();
    }
    history.results.prepend({window, warning, rerun});
    auto *entry = new QAction(caption, history.menu);
    history.menu->insertAction(history.menu->actions().value(0), entry);
    connect(entry, &QAction::triggered, window, [window] {
        if (window->isMinimized())
            window->setWindowState(window->windowState() & ~Qt::WindowMinimized);
        window->show();
        window->raise();
        window->activateWindow();
    });
    updateAnalysisMenus();
    // A successful run opens the same window that its history action restores.
    entry->trigger();
}

void MainWindow::onSimulationFinished(const QString &outputFileName)
{
    if (!analysisForCurrentDesign) return;
    const auto options = simulationManager->simulationSettings();
    const bool coherence = simulationEngine == startCoherenceSimAction ||
                           simulationEngine == startAcceleratedCoherenceSimAction ||
                           simulationEngine == startCoherenceSimWithSelectiveAction;
    analysisTitle += coherence
        ? tr(" · %1 K · %2 fs relaxation").arg(options.temperatureK).arg(options.relaxationFs)
        : tr(" · %1 samples · %2 iterations max · tolerance %3")
              .arg(options.samples).arg(options.maxIterations).arg(options.tolerance);
    auto *window = new WaveformWindow(this, outputFileName);
    addAnalysisResult(waveformHistory, window,
                      qobject_cast<QVBoxLayout *>(window->centralWidget()->layout()), simulationEngine);
}

void MainWindow::onSimulationFailed(const QString &message)
{
    printToStatusBar(message);
    QMessageBox::warning(this, tr("Simulation"), message);
}

QString MainWindow::createAnalysisSnapshot(QString &sourceFileName)
{
    QTemporaryFile snapshot(QDir::temp().filePath(QStringLiteral("ifcn_simulation_XXXXXX.qca")));
    if (!snapshot.open()) {
        QMessageBox::warning(this, tr("Analysis"), tr("Cannot create a temporary QCA file.\n%1")
                             .arg(snapshot.errorString()));
        return {};
    }
    QTextStream out(&snapshot);
    writeQcaDesign(out);
    out.flush();
    if (out.status() != QTextStream::Ok || !snapshot.flush()) {
        QMessageBox::warning(this, tr("Analysis"), tr("Cannot write the current layout.\n%1")
                             .arg(snapshot.errorString()));
        return {};
    }
    const QString path = snapshot.fileName();
    sourceFileName = curFile;
    if (curFile.isEmpty() || curFile == tr("Unnamed")) {
        const QFileInfo info(path);
        sourceFileName = info.dir().filePath(QStringLiteral("untitled_") + info.fileName());
    } else if (!QFileInfo(QFileInfo(curFile).absolutePath()).isWritable()) {
        // Installed examples may live in a read-only application directory.
        const auto id = QCryptographicHash::hash(QFileInfo(curFile).absoluteFilePath().toUtf8(),
                                                  QCryptographicHash::Sha256).toHex().left(12);
        const QDir runs(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                        + "/runs/" + QString::fromLatin1(id));
        if (!QDir().mkpath(runs.absolutePath())) {
            QMessageBox::warning(this, tr("Analysis"), tr("Cannot create %1").arg(runs.absolutePath()));
            return {};
        }
        sourceFileName = runs.filePath(QFileInfo(curFile).fileName());
        printToStatusBar(tr("Saving results in %1").arg(runs.absolutePath()));
    }
    // The worker takes ownership only after the entire snapshot was written.
    snapshot.setAutoRemove(false);
    return path;
}

void MainWindow::slotEnergyAnalysis()
{
    configureEnergyAnalysis(energySettings);
}

void MainWindow::configureEnergyAnalysis(const EnergySettings &initial)
{
    const auto cells = currentSceneCellCount();
    if (!cells) {
        QMessageBox::warning(this, tr("Energy Analysis"), tr("Place QCA cells or map a layout first."));
        return;
    }
    const QString displayName = curFile.isEmpty() || curFile == tr("Unnamed") ? tr("Untitled") : curFile;
    EnergySettingsDialog settings(displayName, int(cells), initial, this);
    if (settings.exec() != QDialog::Accepted) return;
    energySettings = settings.settings();

    QString sourceFileName;
    const QString snapshot = createAnalysisSnapshot(sourceFileName);
    if (!snapshot.isEmpty())
        simulationManager->runEnergyAnalysisForFile(snapshot, sourceFileName, energySettings, snapshot);
}

void MainWindow::onEnergyAnalysisFinished(const EnergyReport &report)
{
    if (!analysisForCurrentDesign) return;
    analysisTitle = tr("%1 ps period · %2 cycles").arg(energySettings.clockPeriodPs).arg(energySettings.cycles)
                  + tr(" · %1 K · %2 fs relaxation").arg(report.info.temperatureK).arg(report.info.relaxationFs);
    auto *dialog = new EnergyResultsDialog(report, this);
    addAnalysisResult(energyHistory, dialog, qobject_cast<QVBoxLayout *>(dialog->layout()), energyAnalysisAction);
}

void MainWindow::onEnergyAnalysisFailed(const QString &message)
{
    QString statusMessage = message;
    printToStatusBar(statusMessage);
    QMessageBox::warning(this, tr("Energy Analysis"), message);
}
