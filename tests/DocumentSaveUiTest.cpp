#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/molecular/MolecularEditor.h"

#include <QApplication>
#include <QCheckBox>
#include <QFileDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>

namespace {
QByteArray readFile(const QString &path)
{
    QFile file(path);
    assert(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

void writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    assert(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
}

bool save(MainWindow *page, bool choose = false)
{
    bool saved = false;
    assert(QMetaObject::invokeMethod(page, choose ? "slotSaveAs" : "slotSave", Q_RETURN_ARG(bool, saved)));
    return saved;
}

void saveProject(MolecularPage *page)
{
    for (auto *action : page->findChildren<QAction *>()) {
        if (action->shortcuts().contains(QKeySequence(QKeySequence::Save))) {
            assert(action->isEnabled());
            action->trigger();
            return;
        }
    }
    qFatal("Missing project save action");
}

// Answer only the expected overwrite prompt. An unrelated warning or a second
// prompt should fail the test instead of silently accepting it.
struct Dialogs {
    QTimer timer;
    QString fileName;
    QString exportSuffix;
    QString expectedPath;
    QMessageBox::StandardButton answer = QMessageBox::No;
    Dialogs()
    {
        QObject::connect(&timer, &QTimer::timeout, [this] {
            auto *modal = QApplication::activeModalWidget();
            if (auto *message = qobject_cast<QMessageBox *>(modal)) {
                assert(!expectedPath.isEmpty() && message->text().contains(QDir::toNativeSeparators(expectedPath)));
                assert(message->defaultButton() == message->button(QMessageBox::No));
                expectedPath.clear();
                message->button(answer)->click();
                answer = QMessageBox::No;
            } else if (auto *dialog = qobject_cast<QFileDialog *>(modal)) {
                assert(!fileName.isEmpty());
                dialog->setDirectory(QFileInfo(fileName).absolutePath());
                if (!exportSuffix.isEmpty()) {
                    for (const auto &filter : dialog->nameFilters())
                        if (filter.contains("*." + exportSuffix)) dialog->selectNameFilter(filter);
                }
                auto *edit = dialog->findChild<QLineEdit *>("fileNameEdit");
                assert(edit);
                edit->setText(QFileInfo(fileName).fileName());
                fileName.clear();
                QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
            }
        });
        timer.start(15);
    }
};

void checkBlankLabels(const QString &fixture, const QString &path)
{
    auto bytes = readFile(fixture);
    assert(bytes.contains("psz=a") && bytes.contains("psz=y"));
    bytes.replace("psz=a", "psz=").replace("psz=y", "psz= \t");
    writeFile(path, bytes);

    MainWindow editor;
    editor.disableStartupRestore();
    assert(editor.loadFile(path, false));
    editor.slotAddLayer();
    assert(save(&editor) && !editor.isWindowModified());
    const auto saved = readFile(path);
    assert(saved != bytes && saved.count("[TYPE:QCADCell]") == 3);
    assert(saved.contains("cell_function=QCAD_CELL_INPUT") && saved.contains("cell_function=QCAD_CELL_OUTPUT"));
    assert(editor.loadFile(path, false));
    assert(editor.layers.size() == 2 && !editor.isWindowModified());
}

void checkLabelDrag(Dialogs &dialogs, const QString &path)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.resize(1200, 760);
    editor.show();
    editor.enterManualDesign();
    editor.slotAddLayer();
    auto *scene = editor.scene;
    const QPoint site(5000, 4000);
    scene->beginFastRenderBuild(2);
    scene->addFastCell(site.x(), site.y(), 1, 0, CellType::InputCell, "signal");
    scene->finalizeFastRenderBuild();
    editor.pushUndoSnapshot();
    dialogs.fileName = path;
    assert(save(&editor, true) && !editor.isWindowModified());
    auto *undo = editor.findChild<QAction *>("editUndo");
    auto *redo = editor.findChild<QAction *>("editRedo");
    assert(undo && redo);
    // Switching layers and undoing edits can replace the graphics item.
    const auto label = [&] {
        auto *cell = qgraphicsitem_cast<QCADCellItem *>(scene->itemAt(site, QTransform()));
        assert(cell && cell->pos() == site && cell->nameLabel);
        return cell->nameLabel;
    };
    // Exercise the mapped records and then the ordinary items loaded from disk.
    for (bool mapped : {true, false}) {
        assert(scene->usesFastCells() == mapped);
        editor.layerComboBox->setCurrentIndex(1);
        editor.selectModeButton->click();
        auto *view = editor.view;
        view->setPreviewMode(PreviewMode::Cells);
        view->setCanvasScale(1.0, view->viewport()->rect().center());
        view->centerOn(site);
        QApplication::processEvents();
        const auto before = label()->pos();
        const auto start = view->mapFromScene(label()->sceneBoundingRect().center());
        const QPoint delta(80, -60);
        const auto send = [&](QEvent::Type type, QPoint point, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, point, view->viewport()->mapToGlobal(point), button, buttons, Qt::NoModifier);
            QApplication::sendEvent(view->viewport(), &event);
        };
        send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, start + delta, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, start + delta, Qt::LeftButton, Qt::NoButton);
        assert(label()->pos() == before + delta && editor.isWindowModified());
        const auto text = label()->sceneBoundingRect();
        const auto bounds = scene->exportContentBounds();
        editor.layerComboBox->setCurrentIndex(0);
        assert(scene->exportContentBounds().contains(text.center()));
        if (mapped) {
            // A pan can expose just the label, with its owning cell off screen.
            QImage patch(160, 60, QImage::Format_RGB32);
            patch.fill(Qt::white);
            const QImage blank = patch;
            QPainter painter(&patch);
            scene->render(&painter, patch.rect(), text);
            painter.end();
            assert(patch != blank);
            assert(scene->exportContentBounds() == bounds);
        }
        editor.layerComboBox->setCurrentIndex(1);
        assert(label()->pos() == before + delta && undo->isEnabled());
        undo->trigger();
        assert(label()->pos() == before && !editor.isWindowModified() && redo->isEnabled());
        redo->trigger();
        assert(label()->pos() == before + delta && editor.isWindowModified());
        assert(save(&editor) && !editor.isWindowModified());
        assert(editor.loadFile(path, false) && !editor.isWindowModified());
        editor.layerComboBox->setCurrentIndex(1);
        assert(label()->pos() == before + delta);
    }
}

void checkContractionHistory(Dialogs &dialogs, const QString &path)
{
    MainWindow editor;
    editor.disableStartupRestore();
    editor.show();
    editor.enterManualDesign();
    auto *scene = editor.scene;
    scene->beginFastRenderBuild(1);
    scene->addFastClock(240, 240, 0);
    scene->addFastClock(340, 240, 1);
    scene->addFastCell(240, 240, 0, 0, CellType::InputCell, "a");
    for (int x = 260; x <= 320; x += 20)
        scene->addFastCell(x, 240, 0, x >= 300 ? 1 : 0, CellType::NormalCell);
    scene->finalizeFastRenderBuild();
    editor.pushUndoSnapshot();
    dialogs.fileName = path;
    assert(save(&editor, true) && editor.currentFilePath() == path);
    const auto savedLayers = editor.layers.size();
    auto *undo = editor.findChild<QAction *>("editUndo");
    auto *redo = editor.findChild<QAction *>("editRedo");
    auto *shorten = editor.findChild<QCheckBox *>("workspaceIoContractCheckBox");
    assert(undo && redo && shorten && !shorten->isChecked());

    // Enter the preview with an unsaved edit and a pending redo.
    editor.slotAddLayer();
    editor.slotAddLayer();
    undo->trigger();
    assert(editor.layers.size() == savedLayers + 1 && editor.isWindowModified());
    assert(undo->isEnabled() && redo->isEnabled());
    shorten->click();
    assert(shorten->isChecked() && scene->fastCellsByLayer().first().size() < 5);
    shorten->click();
    assert(!shorten->isChecked() && scene->fastCellsByLayer().first().size() == 5);
    assert(editor.isWindowModified() && undo->isEnabled() && redo->isEnabled());
    redo->trigger();
    assert(editor.layers.size() == savedLayers + 2 && editor.isWindowModified());
    undo->trigger();
    assert(editor.layers.size() == savedLayers + 1 && editor.isWindowModified());
    undo->trigger();
    assert(editor.layers.size() == savedLayers && !editor.isWindowModified());
    assert(editor.currentFilePath() == path);
}
}

int main(int argc, char **argv)
{
    QTemporaryDir work;
    assert(argc == 2 && work.isValid());
    qputenv("XDG_CONFIG_HOME", work.path().toUtf8());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    UiScale::initialize();
    TabbedMainWindow host;
    host.resize(1400, 850);
    host.show();
    host.activateWindow();
    Dialogs dialogs;
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    const auto qca = work.filePath("A & B.qca");
    assert(tabs && QFile::copy(QString::fromLocal8Bit(argv[1]), qca));
    checkBlankLabels(qca, work.filePath("blank-labels.qca"));
    checkLabelDrag(dialogs, work.filePath("moved-label.qca"));
    checkContractionHistory(dialogs, work.filePath("contraction.qca"));
    auto *a = host.openFileInNewTab(qca);
    const int first = tabs->currentIndex();
    auto *b = host.openFileInNewTab(qca);
    assert(a && b && a != b);
    b->slotAddLayer();
    assert(tabs->tabText(first + 1) == "A && B.qca •");
    for (const auto &name : {"测试 副本", "design.v2"}) {
        dialogs.fileName = work.filePath(name);
        const auto destination = dialogs.fileName + ".qca";
        writeFile(destination, "keep");
        dialogs.expectedPath = destination;
        assert(!save(b, true) && dialogs.expectedPath.isEmpty());
        assert(b->isWindowModified() && b->currentFilePath() == qca && readFile(destination) == "keep");
    }
    for (const QString suffix : {QStringLiteral("pdf"), QStringLiteral("svg")}) {
        auto *action = b->findChild<QAction *>("exportCellLayout");
        assert(action && action->isEnabled());
        dialogs.exportSuffix = suffix;
        const auto base = work.filePath("drawing");
        const auto graphic = base + "." + suffix;
        writeFile(graphic, "keep");
        for (auto answer : {QMessageBox::No, QMessageBox::Yes}) {
            dialogs.fileName = base;
            dialogs.expectedPath = graphic;
            dialogs.answer = answer;
            action->trigger();
            assert(dialogs.fileName.isEmpty() && dialogs.expectedPath.isEmpty());
            const auto data = readFile(graphic);
            if (answer == QMessageBox::No) assert(data == "keep");
            else assert(suffix == "pdf" ? data.startsWith("%PDF") : data.contains("<svg"));
        }
        dialogs.exportSuffix.clear();
    }
    dialogs.fileName = work.filePath("workspace");
    const auto image = dialogs.fileName + ".png";
    writeFile(image, "keep");
    dialogs.expectedPath = image;
    assert(QMetaObject::invokeMethod(b, "slotCaptureFullWindow"));
    assert(dialogs.expectedPath.isEmpty() && readFile(image) == "keep");

    tabs->setCurrentIndex(first);
    a->slotAddLayer();
    a->slotAddLayer();
    assert(save(a) && tabs->tabText(first) == "A && B.qca");
    const auto before = readFile(qca);
    tabs->setCurrentIndex(first + 1);
    dialogs.expectedPath = qca;
    assert(!save(b) && dialogs.expectedPath.isEmpty() && b->isWindowModified());
    assert(readFile(qca) == before);
    dialogs.expectedPath = qca;
    dialogs.answer = QMessageBox::Yes;
    assert(save(b) && dialogs.expectedPath.isEmpty() && !b->isWindowModified() && readFile(qca) != before);
    b->slotAddLayer();
    assert(save(b)); // The confirmed save established a new baseline.

    const auto source = work.filePath("top.sv");
    writeFile(source, "module top; endmodule\n");
    auto *v = host.openFileInNewTab(source);
    assert(v);
    v->verilogSourceEditor->insertPlainText("// draft\n");
    assert(tabs->tabText(tabs->currentIndex()).endsWith(" •"));
    const auto outside = QByteArray("module ext; endmodule\n");
    writeFile(source, outside); // Different contents with the same length.
    dialogs.expectedPath = source;
    assert(!save(v) && dialogs.expectedPath.isEmpty() && readFile(source) == outside);
    assert(v->verilogSourceEditor->document()->isModified());
    const auto copy = work.filePath("local.sv");
    dialogs.fileName = copy;
    assert(save(v, true) && readFile(copy).startsWith("// draft") && readFile(source) == outside);
    assert(tabs->tabText(tabs->currentIndex()) == "local.sv");

    const auto project = work.filePath("chip.molfcn");
    auto *mol = host.openMolecularTab();
    assert(mol && mol->saveAs(project));
    auto *second = host.openMolecularTab(project);
    assert(second);
    mol->place("0_AND_dw", {0, 0});
    saveProject(mol);
    assert(!mol->isWindowModified());
    const auto onDisk = readFile(project);
    second->place("0_AND_dw", {12, 0});
    dialogs.expectedPath = project;
    saveProject(second);
    assert(dialogs.expectedPath.isEmpty() && second->isWindowModified() && readFile(project) == onDisk);

    auto *fpga = host.openArray32Tab();
    const auto array = work.filePath("fpga.molfcn");
    assert(fpga && fpga->saveAs(array));
    auto *inputs = fpga->findChild<QLineEdit *>("arrayInputs");
    assert(inputs);
    inputs->setText("1234abcd");
    inputs->editingFinished();
    assert(fpga->isWindowModified());
    const auto external = readFile(array) + "\n";
    writeFile(array, external);
    dialogs.expectedPath = array;
    saveProject(fpga);
    assert(dialogs.expectedPath.isEmpty() && fpga->isWindowModified() && readFile(array) == external);
}
