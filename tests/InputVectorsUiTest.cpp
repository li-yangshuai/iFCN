#include "simulation/Model.hpp"
#include "ui/UiScale.h"
#include "ui/widgets/typewindow.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <cassert>

namespace {
const QVector<QString> pins{"A", "B", "C"};

template<class T>
T *control(Typewindow &editor, const char *name)
{
    auto *widget = editor.findChild<T *>(name);
    if (!widget) qFatal("Missing vector control %s", name);
    return widget;
}

void trigger(Typewindow &editor, const char *name)
{
    auto *action = control<QAction>(editor, name);
    if (!action->isEnabled()) qFatal("Disabled vector action %s", name);
    action->trigger();
}

// Read the same per-cycle values that a simulation will consume.
QString sequence(const Typewindow &editor)
{
    const auto snapshot = editor.snapshot();
    QStringList cycles;
    for (const auto &bits : snapshot.test_vectors) {
        assert(bits.size() == snapshot.names.size());
        QString cycle;
        for (int bit : bits) cycle += QString::number(bit);
        cycles.append(cycle);
    }
    return cycles.join(' ');
}

void click(QTableView *table, int row, int column)
{
    const auto index = table->model()->index(row, column);
    table->scrollTo(index);
    QApplication::processEvents();
    const auto point = table->visualRect(index).center();
    assert(table->indexAt(point) == index);
    QMouseEvent press(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(table->viewport(), &press);
    QApplication::sendEvent(table->viewport(), &release);
}

void key(QTableView *table, int value)
{
    QKeyEvent press(QEvent::KeyPress, value, Qt::NoModifier);
    QApplication::sendEvent(table, &press);
}

void checkEditing()
{
    Typewindow editor(nullptr, pins);
    editor.show();
    auto *table = control<QTableView>(editor, "vectorTable");
    assert(sequence(editor) == "000" && !editor.isWindowModified());
    click(table, 1, 2);
    assert(sequence(editor) == "010" && editor.isWindowModified());
    key(table, Qt::Key_0);
    assert(sequence(editor) == "000");
    key(table, Qt::Key_1);
    assert(sequence(editor) == "010");
    key(table, Qt::Key_Space);
    assert(sequence(editor) == "000");
    trigger(editor, "vectorUndo");
    assert(sequence(editor) == "010");
    trigger(editor, "vectorRedo");
    assert(sequence(editor) == "000");

    // Lock B high. It must stay high during edits and enumeration.
    key(table, Qt::Key_1);
    click(table, 1, 1);
    assert(table->model()->index(1, 1).data(Qt::CheckStateRole).toInt() == Qt::Checked);
    click(table, 1, 2);
    key(table, Qt::Key_0);
    click(table, 0, 2);
    assert(sequence(editor) == "110");
    trigger(editor, "vectorDuplicate");
    assert(sequence(editor) == "110 110");
    trigger(editor, "vectorUndo");
    assert(sequence(editor) == "110");
    trigger(editor, "vectorRedo");
    assert(sequence(editor) == "110 110");
    trigger(editor, "vectorCombinations");
    assert(sequence(editor) == "010 011 110 111");
    table->setCurrentIndex(table->model()->index(1, 1));
    key(table, Qt::Key_Space);
    trigger(editor, "vectorCombinations");
    assert(sequence(editor) == "000 001 010 011 100 101 110 111");
    trigger(editor, "vectorUndo");
    assert(sequence(editor) == "010 011 110 111");
}

void checkPaste()
{
    Typewindow editor(nullptr, pins);
    auto *clipboard = QApplication::clipboard();
    clipboard->setText("010\n1, 1, 0\n1\t0\t1\n");
    trigger(editor, "vectorPaste");
    assert(sequence(editor) == "010 110 101");
    for (const auto &invalid : {"000\n0x0", "11", "   ", "0,,1,0", "101,"}) {
        clipboard->setText(invalid);
        trigger(editor, "vectorPaste");
        assert(sequence(editor) == "010 110 101");
    }
    // Invalid pastes must not leave a partial vector or an undo entry.
    trigger(editor, "vectorUndo");
    assert(sequence(editor) == "000" && !editor.isWindowModified());
    trigger(editor, "vectorRedo");
    assert(sequence(editor) == "010 110 101");
}

void checkFiles(const QTemporaryDir &dir)
{
    Typewindow editor(nullptr, pins);
    editor.show();
    const auto load = [&](const QByteArray &bytes) {
        QFile source(dir.filePath("source.vt"));
        assert(source.open(QIODevice::WriteOnly));
        assert(source.write(bytes) == bytes.size());
        source.close();
        assert(QMetaObject::invokeMethod(&editor, "loadDataFromFile", Q_ARG(QString, source.fileName())));
    };
    const QByteArray qcaHeader = "%%VECTOR TABLE%%\r\n# from Most Significant Bit to Least Significant Bit:\r\n"
                                 "# C\r\n# A\r\n# B\r\n# The following vector is the active input mask.\r\n";
    load(qcaHeader + "111\r\n010\r\n100\r\n");
    assert(sequence(editor) == "100 001");
    load(qcaHeader + "110\r\n111\r\n");
    assert(sequence(editor) == "100 001");
    load("\xef\xbb\xbf" "C, A, B\r\n1, 0, 0\r\n0, 1, 1\r\n");
    assert(sequence(editor) == "001 110" && !editor.isWindowModified());
    auto *table = control<QTableView>(editor, "vectorTable");
    click(table, 0, 2);
    for (const auto &invalid : {"A,B,C\n0,1,2\n", "A,B,X\n0,0,0\n", "A,B,B\n1,1,1\n"}) {
        load(invalid);
        assert(sequence(editor) == "101 110" && editor.isWindowModified());
    }
    const auto saved = dir.filePath("copy.vt");
    QTimer::singleShot(0, [saved] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->acceptMode() == QFileDialog::AcceptSave);
        dialog->selectFile(saved.left(saved.size() - 3));
        assert(QMetaObject::invokeMethod(dialog, "accept"));
    });
    trigger(editor, "vectorSave");
    assert(!editor.isWindowModified());
    QFile copy(saved);
    assert(copy.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto bytes = copy.readAll();
    assert(bytes.startsWith("A, B, C\n"));
    trigger(editor, "vectorUndo");
    assert(sequence(editor) == "001 110" && editor.isWindowModified());
    load(bytes);
    assert(sequence(editor) == "101 110" && !editor.isWindowModified());

    // Each signal follows its name when the layout's port order changes.
    click(table, 2, 1);
    editor.setInputs({"C", "A", "B"});
    assert(sequence(editor) == "110 011");
    assert(table->model()->index(0, 1).data(Qt::CheckStateRole).toInt() == Qt::Checked);
    editor.setInputs({"B", "D", "C"});
    assert(sequence(editor) == "001 100");
    assert(!control<QAction>(editor, "vectorUndo")->isEnabled());
    editor.setInputs({"B", "B"});
    assert(!editor.canRun());
    editor.setInputs({});
    assert(!editor.canRun() && !control<QAction>(editor, "vectorSave")->isEnabled());
    editor.setInputs({"B,D", "C"});
    assert(!editor.canRun());
    editor.setInputs({"B", "D", "C"});
    assert(editor.canRun() && editor.needsReview() && sequence(editor) == "001 100");
}

void checkControls()
{
    Typewindow editor(nullptr, pins);
    editor.show();
    auto *run = control<QPushButton>(editor, "vectorRun");
    auto *engine = control<QComboBox>(editor, "vectorEngine");
    int requests = 0;
    QObject::connect(&editor, &Typewindow::runRequested, [&](bool coherence) {
        assert(coherence == (requests != 0));
        ++requests;
    });
    run->click();
    editor.setBusy(true);
    assert(!editor.canRun() && !run->isEnabled() && !engine->isEnabled());
    run->click();
    editor.setBusy(false);
    editor.setCoherence(true);
    run->click();
    assert(requests == 2);

    for (int width : {480, 640, 900}) {
        editor.resize(width, 320);
        QApplication::processEvents();
        assert(editor.width() == width);
        QList<QWidget *> controls{run, engine};
        for (auto *button : editor.findChildren<QToolButton *>())
            if (button->defaultAction()) controls.append(button);
        QList<QRect> seen;
        for (auto *widget : controls) {
            const QRect bounds(widget->mapTo(&editor, QPoint()), widget->size());
            assert(widget->isVisible() && !bounds.isEmpty() && editor.rect().contains(bounds));
            for (const auto &previous : seen) assert(!bounds.intersects(previous));
            seen.append(bounds);
        }
    }
    editor.activateWindow();
    QApplication::processEvents();
    auto *table = control<QTableView>(editor, "vectorTable");
    table->setFocus();
    QKeyEvent shortcut(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier);
    QApplication::sendEvent(table, &shortcut);
    assert(requests == 3);
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    UiScale::initialize();
    UiScale::setAppearance("light", 100);
    checkEditing();
    checkPaste();
    checkFiles(dir);
    UiScale::setAppearance("dark", 150);
    checkControls();
}
