#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/molecular/MolecularEditor.h"

#include <QApplication>
#include <QFileDialog>
#include <QLineEdit>
#include <QMessageBox>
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
