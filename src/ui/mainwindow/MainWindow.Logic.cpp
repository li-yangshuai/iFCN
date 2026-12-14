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
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QStatusBar>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QTextStream>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QVBoxLayout>

#include <algorithm>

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

void MainWindow::loadFile(const QString &fileName, bool showStatusMessages)
{
    scene->clearFastRender();
    scene->clearPhaseRecord();

    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (suffix == "ifcn" && shouldMapIfcnFile(fileName)) {
        mapIfcnFile(fileName, showStatusMessages);
        return;
    }

    clearCircuitNodeHighlight();
    if (circuitSchematicView != nullptr) {
        circuitSchematicView->clearCircuit();
    }

    QCADesign design;
    parse_design(fileName.toStdString(), design);

    beginSceneBatchUpdate();

    int layer_size = simon::size(design);

    for(int i = 0; i < layer_size; ++i)
    {
        auto &layer = simon::layers(design)[i];
        if(i == 0)
        {
            if(layers.size() == 0)
            {
                layerComboBox->AddItem(QString::fromStdString( simon::description(layer) ), true); 

                QVector<QGraphicsItem*> cells_layer;

                layers.push_back(cells_layer); 
                // layers[i]->setZValue(i);     //由layerComboBox的索引号决定
                // layers[i]->setVisible(true);

                // scene->addItem(layers[i]);
            }
            else    //layers.size() == 1
                layerComboBox->GetItem(0)->setText( QString::fromStdString( simon::description(layer) ) );
        }
        else
        {
            layerComboBox->AddItem(QString::fromStdString( simon::description(layer) ), true); 

            QVector<QGraphicsItem*> cells_layer;
            layers.push_back(cells_layer); 
            // layers[i]->setZValue(i);     //由layerComboBox的索引号决定
            // layers[i]->setVisible(true);

            // scene->addItem(layers[i]);
        }

        for(auto &cell : layer)
        {
            QCADCellItem *cellItem = new QCADCellItem(cell);
            cellItem->setPos(simon::x(*cellItem), simon::y(*cellItem));     //在scene层添加
            cellItem->setZValue(i);     //由layerComboBox的索引号决定
            cellItem->setVisible(true);
            if (!QString::fromStdString(simon::name(*cellItem)).isEmpty()) {
                cellItem->createNameLabel(QString::fromStdString(simon::name(*cellItem)));
            }
            scene->addItem(cellItem);
            layers[i].push_back(cellItem);
            
        }
    }

    loadClockRegionsFromFile(fileName);
    setCurrentFile(fileName);
    customStatusBar->addMessage(tr("Loaded %1").arg(fileName));
    emit savedname(fileName);
    endSceneBatchUpdate(true);
    resetUndoHistory();
    // curFile = fileName;
    // simfileName = fileName;//for 仿真文件名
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
                             bool showStatusMessage)
{
    scene->clearFastRender();
    clearCircuitNodeHighlight();
    if (!gateLevelMapping->parseGateLevelMappingFile(fileName, showStatusMessage)) {
        return false;
    }
    setCurrentFile(fileName);
    setDirty(true);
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

void MainWindow::loadClockRegionsFromFile(const QString &fileName)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }

    QVector<QCADScene::ClockRegionRecord> regions;
    QTextStream in(&file);
    const QRegularExpression regionPattern(
        QStringLiteral("^#IFCN_CLOCK_REGION\\s+x=(-?\\d+)\\s+y=(-?\\d+)\\s+phase=(-?\\d+)\\s*$"));

    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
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
}

void MainWindow::writeClockRegions(QTextStream &out) const
{
    if (scene == nullptr) {
        return;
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
                             QCACellMode mode, int phase, const QString &name) {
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
        out << "cell_options.dot_diameter=5.000000\n";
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

        static const QPointF dotOffsets[] = {
            QPointF(4.5, -4.5),
            QPointF(4.5, 4.5),
            QPointF(-4.5, 4.5),
            QPointF(-4.5, -4.5)
        };
        for (const QPointF &offset : dotOffsets)
        {
            out << "[TYPE:CELL_DOT]\n";
            out << "x=" << x + offset.x() << "\n";
            out << "y=" << y + offset.y() << "\n";
            out << "diameter=5\n";
            out << "charge=0\n";
            out << "spin=0\n";
            out << "potential=0\n";
            out << "[#TYPE:CELL_DOT]\n";
        }

        if (!name.isEmpty())
        {
            out << "[TYPE:QCADLabel]\n";
            out << "[TYPE:QCADStretchyObject]\n";
            out << "[TYPE:QCADDesignObject]\n";
            out << "x=" << x << "\n";
            out << "y=" << y - 20 << "\n";
            out << "bSelected=FALSE\n";
            writeCellColor(function, phase);
            out << "bounding_box.xWorld=" << x - 10 << "\n";
            out << "bounding_box.yWorld=" << y - 31 << "\n";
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
                const QString name = (function == FCNCellFunction::FIXED)
                    ? (cell.type == CellType::FixedCell_0 ? QStringLiteral("-1.00") : QStringLiteral("1.00"))
                    : cell.name;
                writeCellData(cell.x, cell.y, 18.0, 18.0, function, mode, cell.phase, name);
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
                    QString::fromStdString(simon::name(*cell))
                );
            }
        }

        out << "[#TYPE:QCADLayer]\n";
    }
    //添加 bus layout

    out << "[#TYPE:DESIGN]\n";
    writeClockRegions(out);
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
        const bool preserveIoPreview = ioContractionPreviewActive;
        preserveIoContractionPreviewOnSetCurrentFile = preserveIoPreview;
        setCurrentFile(fileName);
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
        QSettings settings;
        // 保存窗口的设置
        settings.setValue(kMostRecentFile, windowFilePath());

        event->accept();  // 允许窗口关闭
    } else {
        event->ignore();  // 如果取消了保存，则忽略窗口关闭事件
    }
}
bool MainWindow::maybeSave()
{
    if (verilogSourceEditor && verilogSourceEditor->document()->isModified()) {
        const auto choice = QMessageBox::warning(this, tr("Unsaved Verilog"),
            tr("Save changes to the Verilog source?"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (choice == QMessageBox::Cancel) return false;
        if (choice == QMessageBox::Save && !saveVerilogSource(true)) return false;
    }
    if (!isWindowModified()) return true;
    const QMessageBox::StandardButton ret 
        = QMessageBox::warning(this, tr("Unsaved Changes"), tr("Save changes to this design?"),
                QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    switch (ret) {
        case QMessageBox::Save :
            return saveLayout();
        case QMessageBox::Cancel :
            return false;
        default :
            break;
    }
    return true;
}

void MainWindow::setCurrentFile(const QString &fileName)
{
    curFile = fileName;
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

    if ((layers.size() == 0) || (layers.size() == 1 && layers[0].isEmpty())) {
        loadFile(fileName);
        return;
    }

    MainWindow *newMainWindow = new MainWindow;
    newMainWindow->show();
    newMainWindow->loadFile(fileName);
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
    const QString fileName = QFileDialog::getOpenFileName(
        this, tr("Open Design"), QDir::currentPath(),
        tr("Design files (*.ifcn *.qca *.v *.sv);;Verilog source (*.v *.sv);;Layouts (*.ifcn *.qca);;All files (*)"));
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
    }
    const auto content = verilogSourceContent().toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) {
        QMessageBox::warning(this, tr("Save Failed"), tr("Could not write to %1.\n%2")
            .arg(QDir::toNativeSeparators(path), file.errorString()));
        return false;
    }
    verilogSourceFilePath = path;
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
        (verilogSourceEditor->hasFocus() || !isWindowModified()))
        return saveVerilogSource(false);
    return saveLayout();
}

bool MainWindow::saveLayout()
{
    const QString suffix = QFileInfo(curFile).suffix().toLower();
    if(ioContractionRequiresSaveAs || curFile.isEmpty() ||
       curFile == tr("Unnamed") || suffix == "ifcn")
        return slotSaveAs();
    else
        return saveFile(curFile);
}

bool MainWindow::slotSaveAs()
{
    if (curFile.isEmpty() && !isWindowModified() && !currentCanvasHasItemsOrData() &&
        (!verilogSourceFilePath.isEmpty() || !verilogSourceEditor->document()->isEmpty()))
        return saveVerilogSource(true);
    QString fileName;
    while (true) {
        fileName = QFileDialog::getSaveFileName(
            this, tr("Save As"), defaultQcaSavePath(),
            tr("QCA files (*.qca);;All file (*)"));
        if(fileName.isEmpty())
            return false;
        if(!fileName.toLower().endsWith(".qca"))
            fileName += ".qca";

        if ((!ioContractionPreviewActive && !ioContractionRequiresSaveAs) ||
            ioContractionSourceFilePath.isEmpty() ||
            QFileInfo(fileName).absoluteFilePath() !=
                QFileInfo(ioContractionSourceFilePath).absoluteFilePath()) {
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
        scene->setFastLayerVisible(index, true);
    }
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

    for (auto *item : layers.takeAt(index)) {
        scene->removeItem(item);
        delete item;
    }
    layerComboBox->RemoveItem(index);
    updateLayerAndCellZValue();
    if (scene->usesFastCells()) {
        auto records = scene->fastCellsByLayer();
        if (index < records.size()) records.removeAt(index);
        scene->replaceFastCells(records);
        // Visibility follows each surviving layer, not its old numeric index.
        for (int i = index; i < layers.size(); ++i)
            scene->setFastLayerVisible(i, layerComboBox->GetItemInfo(i).visibleChecked);
    }
    refreshInputNames();
    view->setFocus();
    setDirty(true);
    pushUndoSnapshot();
}

void MainWindow::slotCaptureFullWindow()
{
    // 创建 QPixmap，大小与窗口相同
    QPixmap screenshot(this->size());

    // 使用 QPainter 将窗口内容渲染到 QPixmap
    QPainter painter(&screenshot);
    this->render(&painter);

    // 保存截图
    QString fileName = QFileDialog::getSaveFileName(this, tr("Save Screenshot"),
                                                    "."+ QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") + ".png",
                                                    tr("Images (*.png *.xpm *.jpg *.pdf)"));
    if (!fileName.isEmpty()) {
        screenshot.save(fileName);
        QString message = "The full screen has been captured and the file is saved in " + fileName +" ;";
        printToStatusBar(message);
    }
}

void MainWindow::onSimulationFinished(const QString &outputFileName)
{
    auto *viewer = new WaveformWindow(nullptr, outputFileName);
    viewer->setAttribute(Qt::WA_DeleteOnClose);
    viewer->show();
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
    const auto cells = currentSceneCellCount();
    if (!cells) {
        QMessageBox::warning(this, tr("Energy Analysis"), tr("Place QCA cells or map a layout first."));
        return;
    }
    const QString displayName = curFile.isEmpty() || curFile == tr("Unnamed") ? tr("Untitled") : curFile;
    EnergySettingsDialog settings(displayName, int(cells), energySettings, this);
    if (settings.exec() != QDialog::Accepted) return;
    energySettings = settings.settings();

    QString sourceFileName;
    const QString snapshot = createAnalysisSnapshot(sourceFileName);
    if (!snapshot.isEmpty())
        simulationManager->runEnergyAnalysisForFile(snapshot, sourceFileName, energySettings, snapshot);
}

void MainWindow::onEnergyAnalysisFinished(const EnergyReport &report)
{
    printToStatusBar(report.message);
    auto *dialog = new EnergyResultsDialog(report, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &EnergyResultsDialog::waveformRequested, this, &MainWindow::onSimulationFinished);
    dialog->show();
}

void MainWindow::onEnergyAnalysisFailed(const QString &message)
{
    QString statusMessage = message;
    printToStatusBar(statusMessage);
    QMessageBox::warning(this, tr("Energy Analysis"), message);
}
