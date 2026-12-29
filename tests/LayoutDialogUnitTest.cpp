#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/widgets/LayoutDialog.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <cassert>

namespace {
QPushButton *methodButton(QWidget *parent, LayoutMethod method)
{
    for (auto *button : parent->findChildren<QPushButton *>())
        if (button->accessibleName() == LayoutMethods::title(method)) return button;
    return nullptr;
}

void checkFamily(QWidget *parent, QTabBar *family, bool sequential)
{
    assert(family && family->count() == 2 && family->isVisible());
    assert(family->parentWidget()->height() > 0 && !family->visibleRegion().isEmpty());
    assert(family->tabText(0) == "Combinational" && family->tabText(1) == "Sequential");
    assert(family->currentIndex() == (sequential ? 1 : 0));
    assert(LayoutMethods::combinational.size() == 5 && LayoutMethods::sequential.size() == 2);
    const std::array<LayoutMethod, 5> publicationOrder = {
        LayoutMethod::Heuristic, LayoutMethod::Irregular, LayoutMethod::Fixed2DDWave,
        LayoutMethod::Large2DDWave, LayoutMethod::MultiAgent
    };
    assert(LayoutMethods::combinational == publicationOrder);
    for (auto *button : parent->findChildren<QPushButton *>())
        assert(button->accessibleName() != "2DDWave-LGD Max");
    for (auto method : LayoutMethods::combinational) {
        auto *choice = methodButton(parent, method);
        assert(choice && choice->isVisible() == !sequential);
    }
    for (auto method : LayoutMethods::sequential) {
        auto *choice = methodButton(parent, method);
        assert(choice && choice->isVisible() == sequential);
    }
}

void checkCompactDialog()
{
    UiScale::setAppearance("light", 150);
    LayoutOptions options;
    options.clockScheme = "2DDWave"; // Includes the extra LGD link in the GA controls.
    const QString file = "long_verilog_source_file_name_with_a_visible_extension.sv";
    LayoutDialog dialog(options, true, file);
    dialog.show();
    auto *scroll = dialog.findChild<QScrollArea *>();
    auto *source = dialog.findChild<QComboBox *>("layoutSource");
    auto *run = dialog.findChild<QPushButton *>("runLayout");
    auto *family = dialog.findChild<QTabBar *>("circuitFamily");
    auto *candidates = dialog.findChild<QLineEdit *>("iiCandidates");
    assert(scroll && source && run && family && candidates);
    const auto exposed = [](QWidget *control) {
        return control && control->isVisible() && !control->visibleRegion().isEmpty();
    };

    // Repeatedly shrink and restore. Include the logical area left after
    // window decorations on a 640 x 480 desktop.
    for (const auto size : {QSize(924, 616), QSize(800, 600), QSize(640, 480), QSize(612, 424), QSize(924, 616)}) {
        dialog.resize(size);
        QApplication::processEvents();
        assert(dialog.size() == size && UiScale::percent() == 150);
        const bool desktop = size.width() >= 900;
        assert(dialog.font().pixelSize() >= (desktop ? 15 : 12));
        assert(source->font().pixelSize() == dialog.font().pixelSize());
        for (auto method : LayoutMethods::all) {
            const bool sequential = method == LayoutMethod::RegisterCut || method == LayoutMethod::CyclicFeedback;
            family->setCurrentIndex(sequential ? 1 : 0);
            auto *choice = methodButton(&dialog, method);
            assert(choice);
            choice->click();
            QApplication::processEvents();
            QApplication::processEvents();
            assert(dialog.options().method == method);
            assert(exposed(source) && source->currentText().endsWith(file));
            assert(exposed(family) && exposed(choice) && exposed(run));
            assert(!scroll->horizontalScrollBar()->isVisible() && !scroll->verticalScrollBar()->isVisible());
            if (method == LayoutMethod::Heuristic) {
                assert(exposed(dialog.findChild<QSpinBox *>("gridBudgetSeconds")));
                const auto previews = dialog.findChildren<QToolButton *>("clockPreview");
                assert(previews.size() == 3);
                for (auto *preview : previews) {
                    assert(exposed(preview) && !preview->icon().isNull());
                    const int side = preview->iconSize().width();
                    assert(side >= (desktop ? 96 : 64));
                    assert(preview->width() >= side);
                    assert(preview->height() >= side + preview->fontMetrics().height());
                }
            }
            if (method == LayoutMethod::CyclicFeedback) {
                assert(exposed(dialog.findChild<QCheckBox *>("alignStateOutputs")));
                candidates->setText("3");
                QApplication::processEvents();
                assert(exposed(dialog.findChild<QLabel *>("layoutValidationError")));
                assert(exposed(run) && !run->isEnabled());
                candidates->setText("4,8,12,16");
                assert(run->isEnabled());
            }
        }
    }
}

void checkOptions()
{
    LayoutDialog dialog({}, true, "source.v");
    dialog.show();
    QApplication::processEvents();
    auto *run = dialog.findChild<QPushButton *>("runLayout");
    assert(run && run->isEnabled());
    assert(dialog.selectedFile().isEmpty());
    assert(dialog.options().maxAttempts == 200);
    checkFamily(&dialog, dialog.findChild<QTabBar *>("circuitFamily"), false);
    const auto randomClock = QStringLiteral("Circuit Placement and Routing Algorithm Design for Random Clocking");
    assert(LayoutMethods::title(LayoutMethod::Irregular) == randomClock);
    assert(dialog.findChild<QLabel *>("heading")->text() == randomClock);
    auto *randomButton = methodButton(&dialog, LayoutMethod::Irregular);
    assert(randomButton->findChild<QLabel *>("methodTitle")->text() == "Random Clocking");
    assert(randomButton->toolTip().contains(randomClock));
    methodButton(&dialog, LayoutMethod::Heuristic)->click();
    assert(dialog.options().clockScheme == "USE");
    auto *shortcut = dialog.findChild<QLabel *>("lgdShortcut");
    assert(shortcut && !shortcut->isVisible());
    assert(LayoutMethods::title(LayoutMethod::Heuristic).contains("GA+A*"));
    for (auto *button : dialog.findChildren<QToolButton *>())
        if (button->text() == "2DDWave") button->click();
    assert(dialog.options().clockScheme == "2DDWave");
    assert(dialog.options().method == LayoutMethod::Heuristic);
    assert(shortcut->isVisible() && shortcut->text().contains("2DDWave-LGD"));
    shortcut->linkActivated("lgd");
    auto *fixedButton = methodButton(&dialog, LayoutMethod::Fixed2DDWave);
    assert(fixedButton->isChecked() && dialog.options().method == LayoutMethod::Fixed2DDWave);
    assert(dialog.findChild<QLabel *>("heading")->text() == "2DDWave-LGD");
    assert(dialog.findChild<QLabel *>("description")->text().contains("Layered Graph Drawing"));
    methodButton(&dialog, LayoutMethod::Heuristic)->click();
    assert(dialog.options().clockScheme == "2DDWave" && shortcut->isVisible());
    for (auto *button : dialog.findChildren<QToolButton *>())
        if (button->text() == "RES") button->click();
    assert(!shortcut->isVisible() && dialog.options().method == LayoutMethod::Heuristic);
    auto *automatic = dialog.findChild<QRadioButton *>("automaticGrid");
    auto *manual = dialog.findChild<QRadioButton *>("manualGrid");
    auto *goal = dialog.findChild<QComboBox *>("gridGoal");
    auto *budget = dialog.findChild<QSpinBox *>("gridBudgetSeconds");
    auto *width = dialog.findChild<QSpinBox *>("gridWidth");
    auto *height = dialog.findChild<QSpinBox *>("gridHeight");
    assert(automatic && manual && automatic->isChecked() && dialog.options().automaticGrid);
    assert(goal && goal->isVisible() && !dialog.options().firstFeasible);
    assert(budget && budget->isVisible() && budget->value() == 60);
    assert(width && height && !width->isVisible() && !height->isVisible());
    goal->setCurrentIndex(goal->findData(true));
    budget->setValue(12);
    assert(dialog.options().firstFeasible && dialog.options().gridBudgetSeconds == 12);
    assert(dialog.options().timeBudgetSeconds == 120.0);
    manual->click();
    assert(!dialog.options().automaticGrid && !goal->isVisible() && !budget->isVisible());
    assert(width->isVisible() && height->isVisible() && width->value() == 20 && height->value() == 20);
    for (auto *spin : dialog.findChildren<QSpinBox *>())
        if (spin->isVisible()) spin->setValue(0);
    const auto ga = dialog.options();
    assert(ga.width == 1 && ga.height == 1 && ga.population == 2 && ga.generations == 1);
    automatic->click();
    assert(dialog.options().automaticGrid && goal->isVisible() && budget->value() == 12);
    assert(!width->isVisible() && !height->isVisible() && dialog.options().firstFeasible);
    LayoutDialog restored(ga, true, "source.v");
    assert(restored.findChild<QRadioButton *>("manualGrid")->isChecked());
    assert(restored.findChild<QComboBox *>("gridGoal")->currentData().toBool());
    assert(restored.findChild<QSpinBox *>("gridBudgetSeconds")->value() == 12);

    methodButton(&dialog, LayoutMethod::Fixed2DDWave)->click();
    assert(dialog.options().method == LayoutMethod::Fixed2DDWave);
    assert(!run->isEnabled()); // No backend in this test.
    QList<QCheckBox *> exports;
    for (auto *box : dialog.findChildren<QCheckBox *>())
        if (box->isVisible()) exports.append(box);
    assert(exports.size() == 3);
    for (auto *box : exports) {
        if (box->text().contains("LaTeX")) box->click();
    }
    const auto fixed = dialog.options();
    assert(fixed.generateLatex && !fixed.generateVisualizations && !fixed.generateStageSnapshots);
    auto *family = dialog.findChild<QTabBar *>("circuitFamily");
    family->setCurrentIndex(1);
    family->setCurrentIndex(0);
    assert(dialog.options().method == LayoutMethod::Fixed2DDWave);
    assert(dialog.findChild<QLabel *>("heading")->text() == "2DDWave-LGD");
    assert(dialog.findChild<QLabel *>("backendStatus")->isVisible() && !run->isEnabled());
    for (auto *box : exports) assert(box->isVisible());
    assert(dialog.options().generateLatex);
    methodButton(&dialog, LayoutMethod::Large2DDWave)->click();
    assert(dialog.options().method == LayoutMethod::Large2DDWave);
    assert(dialog.findChild<QLabel *>("heading")->text() == "2DDWave-LGD Large");
    assert(dialog.findChild<QLabel *>("description")->text().contains("initial layout"));
    assert(!dialog.findChild<QLabel *>("backendStatus")->isVisible());
    assert(dialog.findChild<QLabel *>("largeBackendStatus")->isVisible() && !run->isEnabled());
    assert(!dialog.findChild<QLabel *>("exportHeading")->isVisible());
    for (auto *box : exports) assert(!box->isVisible());
    assert(!dialog.options().generateLatex);
    methodButton(&dialog, LayoutMethod::Fixed2DDWave)->click();
    assert(dialog.options().generateLatex);
    assert(dialog.findChild<QLabel *>("backendStatus")->isVisible() && !run->isEnabled());
    for (auto *box : exports) assert(box->isVisible());
    methodButton(&dialog, LayoutMethod::MultiAgent)->click();
    assert(dialog.options().method == LayoutMethod::MultiAgent);
    assert(run->isEnabled());
    for (auto *box : exports) assert(!box->isVisible());
    assert(dialog.options().phaseCount == 4 && dialog.options().maxAttempts == 200);
}

void checkSequentialOptions()
{
    LayoutDialog dialog({}, true, "source.v");
    dialog.resize(800, 600);
    dialog.show();
    QApplication::processEvents();
    auto *family = dialog.findChild<QTabBar *>("circuitFamily");
    auto *run = dialog.findChild<QPushButton *>("runLayout");
    auto *error = dialog.findChild<QLabel *>("layoutValidationError");
    auto *states = dialog.findChild<QLineEdit *>("statePairs");
    auto *intervals = dialog.findChild<QLineEdit *>("iiCandidates");
    auto *limit = dialog.findChild<QSpinBox *>("maxSamePhase");
    auto *spacing = dialog.findChild<QSpinBox *>("sequentialSpacing");
    auto *clock = dialog.findChild<QComboBox *>("sequentialClock");
    auto *seeds = dialog.findChild<QCheckBox *>("feedbackPlacementSeeds");
    auto *align = dialog.findChild<QCheckBox *>("alignStateOutputs");
    assert(family && run && error && states && intervals && limit && spacing && clock && seeds && align);
    methodButton(&dialog, LayoutMethod::MultiAgent)->click();
    family->setCurrentIndex(1);
    checkFamily(&dialog, family, true);
    assert(dialog.options().method == LayoutMethod::RegisterCut && run->isEnabled());
    assert(states->isVisible() && states->text().isEmpty() && dialog.options().statePairs.isEmpty());
    assert(intervals->isVisible() && intervals->text() == "4,8,12,16");
    assert(limit->minimum() == 1 && limit->maximum() == 4 && limit->value() == 4);
    assert(spacing->minimum() == 2 && spacing->value() == 5);
    assert(!clock->isVisible() && !seeds->isVisible() && !align->isVisible());

    states->setText("d,q");
    assert(!run->isEnabled() && !error->text().isEmpty());
    states->setText("d:q, d1:q1");
    assert(run->isEnabled() && error->text().isEmpty());
    for (auto invalid : {"", "0", "-4", "6", "4,4", "4,,8", "4,x"}) {
        intervals->setText(invalid);
        assert(!run->isEnabled() && !error->text().isEmpty());
    }
    QStringList candidates;
    for (int i = 1; i <= 16; ++i) candidates << QString::number(i * 4);
    intervals->setText(candidates.join(','));
    assert(run->isEnabled());
    intervals->setText(candidates.join(',') + ",68");
    assert(!run->isEnabled() && !error->text().isEmpty());
    family->setCurrentIndex(0);
    checkFamily(&dialog, family, false);
    assert(dialog.options().method == LayoutMethod::MultiAgent && run->isEnabled());
    assert(error->text().isEmpty() && !states->isVisible());
    family->setCurrentIndex(1);
    assert(!run->isEnabled());
    intervals->setText("8,12");
    limit->setValue(3);
    spacing->setValue(7);
    const auto cut = dialog.options();
    assert(run->isEnabled() && cut.statePairs == "d:q, d1:q1" && cut.iiCandidates == "8,12");
    assert(cut.maxSamePhase == 3 && cut.cutSpacing == 7 && cut.phaseCount == 4);

    methodButton(&dialog, LayoutMethod::CyclicFeedback)->click();
    assert(clock->isVisible() && seeds->isVisible() && align->isVisible());
    assert(clock->count() == 2 && clock->currentText().contains("Free") && !dialog.options().useFixedClock);
    assert(spacing->value() == 2 && limit->value() == 3);
    spacing->setValue(4);
    clock->setCurrentIndex(clock->findData(true));
    seeds->click();
    align->click();
    const auto feedback = dialog.options();
    assert(feedback.method == LayoutMethod::CyclicFeedback && run->isEnabled());
    assert(clock->currentText().contains("USE") && feedback.useFixedClock);
    assert(feedback.feedbackPlacementSeeds && feedback.alignStateOutputs);
    assert(feedback.feedbackSpacing == 4 && feedback.cutSpacing == 7);
    methodButton(&dialog, LayoutMethod::RegisterCut)->click();
    assert(spacing->value() == 7 && !clock->isVisible() && !seeds->isVisible() && !align->isVisible());
    methodButton(&dialog, LayoutMethod::CyclicFeedback)->click();
    family->setCurrentIndex(0);
    family->setCurrentIndex(1);
    assert(dialog.options().method == LayoutMethod::CyclicFeedback && spacing->value() == 4);
    assert(seeds->isChecked() && align->isChecked() && clock->currentData().toBool());
    assert(states->text() == cut.statePairs && intervals->text() == cut.iiCandidates);
    states->clear();
    assert(dialog.options().statePairs.isEmpty() && run->isEnabled());
}

void checkBackendIsolation()
{
    // Use this executable as a probe that has only the Large runtime.
    qputenv("IFCN_LAYOUT_PYTHON", QApplication::applicationFilePath().toLocal8Bit());
    LayoutOptions options;
    options.method = LayoutMethod::Fixed2DDWave;
    LayoutDialog dialog(options, true, "source.v");
    methodButton(&dialog, LayoutMethod::Large2DDWave)->click();
    auto *run = dialog.findChild<QPushButton *>("runLayout");
    const auto probes = dialog.findChildren<QProcess *>();
    assert(probes.size() == 2);
    for (auto *probe : probes)
        if (probe->state() != QProcess::NotRunning) probe->waitForFinished(3000);
    assert(run->isEnabled());
    methodButton(&dialog, LayoutMethod::Fixed2DDWave)->click();
    assert(!run->isEnabled());
    methodButton(&dialog, LayoutMethod::Large2DDWave)->click();
    assert(run->isEnabled() && dialog.findChildren<QProcess *>().size() == 2);
}

void captureLayouts(const QDir &output)
{
    assert(output.mkpath("."));
    qApp->setStyle("Fusion");
    UiScale::initialize();
    UiScale::settings().remove("recent/designs");
    const QFileInfo source(qEnvironmentVariable("IFCN_UI_SCREENSHOT_INPUT"));
    for (const QString &lang : {QStringLiteral("en"), QStringLiteral("zh_CN")}) {
        UiScale::setLanguage(lang);
        const auto suffix = lang == "en" ? QStringLiteral(".png") : QStringLiteral("-zh.png");
        TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
        host.resize(1500, 900);
        host.show();
        QApplication::processEvents();
        assert(host.grab().save(output.filePath("start" + suffix)));
        LayoutOptions options;
        options.method = LayoutMethod::Large2DDWave;
        LayoutDialog dialog(options, source.isFile(), source.filePath(), &host);
        dialog.resize(924, 616);
        dialog.show();
        if (auto *probe = dialog.findChild<QProcess *>()) probe->waitForFinished(15000);
        QApplication::processEvents();
        assert(dialog.grab().save(output.filePath("large" + suffix)));
        if (lang == "en") {
            methodButton(&dialog, LayoutMethod::Heuristic)->click();
            for (auto *button : dialog.findChildren<QToolButton *>())
                if (button->text() == "2DDWave") button->click();
            QApplication::processEvents();
            assert(dialog.findChild<QLabel *>("lgdShortcut")->isVisible());
            assert(dialog.grab().save(output.filePath("2ddwave-selection.png")));
        }
    }
}

template<typename Launch>
void checkLaunch(LayoutMethod method, bool canRun, Launch launch)
{
    bool opened = false;
    QTimer::singleShot(0, [&] {
        auto *dlg = qobject_cast<LayoutDialog *>(QApplication::activeModalWidget());
        assert(dlg && dlg->options().method == method);
        const bool sequential = method == LayoutMethod::RegisterCut || method == LayoutMethod::CyclicFeedback;
        checkFamily(dlg, dlg->findChild<QTabBar *>("circuitFamily"), sequential);
        assert(methodButton(dlg, method)->isChecked());
        assert(dlg->findChild<QPushButton *>("runLayout")->isEnabled() == canRun);
        if (sequential) dlg->findChild<QLineEdit *>("statePairs")->setText("d:q");
        opened = true;
        dlg->reject();
    });
    launch();
    assert(opened);
}

void checkSourceAndLauncher(const QString &path)
{
    TabbedMainWindow window(TabbedMainWindow::InitialPage::FCN);
    window.resize(1500, 900);
    window.show();
    QApplication::processEvents();
    auto *tabs = qobject_cast<QStackedWidget *>(window.centralWidget());
    auto *editor = qobject_cast<MainWindow *>(tabs->currentWidget());
    auto *family = editor->view->findChild<QTabBar *>("startCircuitFamily");
    checkFamily(editor->view, family, false);
    const QStringList scales{"≤ 30 nodes", "119 nodes*", "≤ 237 nodes",
                             "8201 nodes*", "119 nodes*", "48 nodes*", "32 nodes*"};
    for (size_t i = 0; i < LayoutMethods::all.size(); ++i) {
        auto *choice = methodButton(editor->view, LayoutMethods::all[i]);
        for (auto *id : {"methodHint", "methodLayout", "methodScale"}) {
            auto *label = choice->findChild<QLabel *>(id);
            assert(label && !label->isHidden() && !label->text().isEmpty());
            assert(choice->accessibleDescription().contains(label->text()));
        }
        assert(choice->findChild<QLabel *>("methodScale")->text() == scales.at(i));
    }
    auto *note = methodButton(editor->view, LayoutMethod::Heuristic)->parentWidget()->findChild<QLabel *>("methodScaleNote");
    assert(note && note->text().contains("recommended"));
    const auto checkOrder = [&] {
        QPoint previous(-1, -1);
        for (const auto method : LayoutMethods::combinational) {
            const auto top = methodButton(editor->view, method)->geometry().topLeft();
            assert(top.y() > previous.y() || (top.y() == previous.y() && top.x() > previous.x()));
            previous = top;
        }
    };
    checkOrder();
    auto *fixed = methodButton(editor->view, LayoutMethod::Fixed2DDWave);
    auto *large = methodButton(editor->view, LayoutMethod::Large2DDWave);
    assert(fixed->toolTip().contains("2DDWave-LGD Large"));
    assert(large->toolTip().contains("8,255") && large->toolTip().contains("initial layout"));
    auto *title = large->findChild<QLabel *>("methodTitle");
    for (QSize size : {QSize(1366, 768), QSize(1024, 600), QSize(740, 520), QSize(1100, 720)}) {
        window.resize(size);
        QApplication::processEvents();
        checkFamily(editor->view, family, false);
        checkOrder();
        assert(title->width() >= title->sizeHint().width());
        for (auto method : LayoutMethods::combinational) {
            auto *choice = methodButton(editor->view, method);
            QList<QRect> previous;
            for (auto *id : {"methodTitle", "methodHint", "methodLayout", "methodScale"}) {
                auto *label = choice->findChild<QLabel *>(id);
                assert(label->isVisible() && choice->rect().contains(label->geometry()));
                for (auto rect : previous) assert(!rect.intersects(label->geometry()));
                previous.append(label->geometry());
            }
        }
    }
    checkLaunch(LayoutMethod::Large2DDWave, false, [&] { large->click(); });
    family->setCurrentIndex(1);
    QApplication::processEvents();
    checkFamily(editor->view, family, true);
    assert(!note->isVisible());
    auto *seqNote = methodButton(editor->view, LayoutMethod::RegisterCut)->parentWidget()->findChild<QLabel *>("methodScaleNote");
    assert(seqNote && seqNote->isVisible() && seqNote->text().contains("16 register"));
    for (auto method : LayoutMethods::sequential)
        checkLaunch(method, false, [&] { methodButton(editor->view, method)->click(); });
    window.resize(1500, 900);
    QApplication::processEvents();
    checkFamily(editor->view, family, true);
    family->setCurrentIndex(0);
    checkFamily(editor->view, family, false);
    checkLaunch(LayoutMethod::Fixed2DDWave, false, [&] { fixed->click(); });
    assert(editor->verilogSourceContent().isEmpty());
    assert(!window.openFileInNewTab(path)); // No such file yet.
    QFile file(path);
    for (const auto &invalid : {QByteArray("// invalid byte \xff"), QByteArray("// truncated \xe4\xb8")}) {
        assert(file.open(QIODevice::WriteOnly));
        assert(file.write(invalid) == invalid.size());
        file.close();
        assert(!window.openFileInNewTab(path) && tabs->count() == 1);
    }
    assert(file.open(QIODevice::WriteOnly));
    file.write("\xef\xbb\xbf// \xe8\xbe\x93\xe5\x85\xa5\n");
    file.write("module foo(a,b,y); input a,b; output y; assign y=a&b; endmodule\n");
    file.close();

    editor->verilogSourceEditor->setPlainText("// unsaved");
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    QWidget *viewport = editor->verilogSourceEditor->viewport();
    QDragEnterEvent enter(QPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &enter);
    assert(enter.isAccepted());
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &drop);
    assert(drop.isAccepted() && tabs->count() == 2);
    assert(editor->verilogSourceContent() == "// unsaved");
    auto *next = qobject_cast<MainWindow *>(tabs->currentWidget());
    assert(next->verilogSourcePath() == path && next->verilogSourceContent().contains("module foo"));
    next->verilogSourceEditor->appendPlainText("// changed");
    const QString edited = next->verilogSourceContent();
    auto *primary = next->findChild<QToolButton *>("primaryAlgorithmButton");
    assert(primary && primary->menu());
    const auto actions = primary->menu()->actions();
    assert(actions.size() == LayoutMethods::all.size() + 2);
    assert(actions[0]->isSeparator() && actions[0]->text() == "Combinational");
    int index = 1;
    for (auto method : LayoutMethods::combinational) {
        auto *action = actions[index++];
        assert(action->text() == LayoutMethods::title(method));
        if (method == LayoutMethod::Fixed2DDWave || method == LayoutMethod::Large2DDWave)
            checkLaunch(method, false, [&] { action->trigger(); });
    }
    assert(actions[index]->isSeparator() && actions[index]->text() == "Sequential");
    ++index;
    for (auto method : LayoutMethods::sequential) {
        auto *action = actions[index++];
        assert(action->text() == LayoutMethods::title(method));
        checkLaunch(method, true, [&] { action->trigger(); });
    }
    // Canceling a method change keeps the editor buffer and the last accepted method.
    checkLaunch(LayoutMethod::Irregular, true, [&] {
        next->findChild<QToolButton *>("verilogGenerateButton")->click();
    });
    assert(tabs->count() == 2 && tabs->currentWidget() == next);
    assert(next->verilogSourcePath() == path && next->verilogSourceContent() == edited);
    assert(next->verilogSourceEditor->document()->isModified());
    assert(!QDir(QFileInfo(path).absoluteDir().filePath("design_source_generate")).exists());

    // Closing the entire host must give the source editor a chance to cancel.
    QTimer::singleShot(0, [] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        assert(box && box->windowTitle() == "Unsaved Verilog");
        box->button(QMessageBox::Cancel)->click();
    });
    assert(!window.close());
    assert(window.isVisible() && next->verilogSourceContent() == edited);
    assert(next->verilogSourceEditor->document()->isModified());
}
}

int main(int argc, char **argv)
{
    if (argc == 4 && QByteArray(argv[1]) == "-B" && QByteArray(argv[2]) == "-c") {
        const QByteArray imports(argv[3]);
        return imports.contains("solver_executable()") && !imports.contains("NormalGraphDraw") ? 0 : 1;
    }
    QTemporaryDir dir;
    assert(dir.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    qputenv("IFCN_NONINTERACTIVE", "1");
    const auto python = qgetenv("IFCN_LAYOUT_PYTHON");
    qputenv("IFCN_LAYOUT_PYTHON", dir.filePath("missing-python").toUtf8());
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-layout-dialog-test");
    if (argc == 3 && QByteArray(argv[1]) == "--compact") {
        app.setStyle("Fusion");
        UiScale::setLanguage(QString::fromLocal8Bit(argv[2]));
        UiScale::initialize();
        checkCompactDialog();
        return 0;
    }
    for (const auto &language : {"en", "zh_CN"}) {
        const auto result = QProcess::execute(app.applicationFilePath(), {"--compact", language});
        if (result != 0) qFatal("Layout dialog did not fit (%s)", language);
    }
    checkOptions();
    checkSequentialOptions();
    checkSourceAndLauncher(dir.filePath("design.v"));
    checkBackendIsolation();
    if (const auto output = qEnvironmentVariable("IFCN_LAYOUT_SCREENSHOTS"); !output.isEmpty()) {
        qputenv("IFCN_LAYOUT_PYTHON", python);
        captureLayouts(QDir(output));
    }
}
