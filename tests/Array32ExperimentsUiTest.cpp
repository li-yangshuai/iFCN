#include "molecular/Array32.h"
#include "molecular/Array32Logic.h"
#include "ui/UiScale.h"
#include "ui/molecular/Array32Experiments.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>

using namespace mol::fpga;

namespace
{
void check(bool ok, const char *why)
{
    if (!ok)
        qFatal("%s", why);
}

template <class T> T *get(QWidget *root, const char *name)
{
    auto *widget = root->findChild<T *>(name);
    if (!widget)
        qFatal("Missing %s", name);
    return widget;
}

void waitFor(QPushButton *button)
{
    QElapsedTimer timer;
    timer.start();
    while (!button->isEnabled() && timer.elapsed() < 60000) {
        qApp->processEvents();
        QThread::msleep(1);
    }
    check(button->isEnabled(), "Array replay timeout");
    qApp->processEvents();
}

qint64 value(QTableWidget *table, int row, int column)
{
    auto *item = table->item(row, column);
    check(table->isVisible() && item, "Missing result");
    bool ok = false;
    const auto x = QLocale().toLongLong(item->text(), &ok);
    check(ok, "Expected numeric result");
    return x;
}

void capture(QDialog *dialog, const QString &stem)
{
    const auto dir = qEnvironmentVariable("IFCN_ARRAY32_SCREENSHOTS");
    if (!dir.isEmpty())
        check(dialog->grab().save(dir + "/" + stem + ".png"), "Could not save replay screenshot");
}

void checkTiming(QDialog *dialog)
{
    auto *circuit = get<QComboBox>(dialog, "timingCircuit");
    auto *order = get<QComboBox>(dialog, "timingOrder");
    auto *run = get<QPushButton>(dialog, "timingRun");
    auto *table = get<QTableWidget>(dialog, "timingSummary");
    auto *trace = get<QTableView>(dialog, "timingDetails");
    auto *errors = get<QCheckBox>(dialog, "timingErrorsOnly");
    check(circuit->count() == 13 && order->count() == 2, "Missing circuit or input group");
    waitFor(run);
    check(circuit->currentData() == "c17" && value(table, 0, 2) == 25, "Initial c17 replay failed");
    const auto cell = [trace](int row, int col) { return trace->model()->index(row, col).data().toString(); };
    check(cell(0, 1) == "5288" && cell(0, 2) == "00000015" && cell(0, 3) == "00000003" &&
              cell(0, 4) == "00000000" && cell(0, 5) == "00000003",
          "Unexpected first c17 frame");
    capture(dialog, "experiment-timing");
    errors->click();
    check(trace->model()->rowCount() == 25, "Incorrect trace filter");
    errors->click();
    check(trace->model()->rowCount() == 32, "Trace filter did not reset");

    // Independent archived QLL traces, at k + 5288 after the 128 guard frames.
    struct Reference {
        const char *name;
        int count, first, repeat;
    };
    const Reference expected[] = {{"c17", 32, 25, 22},
                                  {"mux41", 64, 31, 34},
                                  {"fa", 8, 6, 8},
                                  {"parity16", 65536, 32780, 32790},
                                  {"HA", 4096, 2818, 2889},
                                  {"mux21", 4096, 2035, 2028},
                                  {"xnor2", 4096, 2082, 2073},
                                  {"par_gen", 4096, 2024, 2100},
                                  {"b1_r2", 4096, 2835, 2853},
                                  {"xor", 4096, 2082, 2073},
                                  {"1bitAdderMaj", 4096, 1399, 1384},
                                  {"paper_2ddwave_carry_demo", 4096, 1775, 1714}};
    for (int group = 0; group < 2; ++group) {
        order->setCurrentIndex(group);
        for (const auto &ref : expected) {
            const int row = circuit->findData(QString::fromLatin1(ref.name));
            check(row > 0, "Missing expected preset");
            circuit->setCurrentIndex(row);
            run->click();
            waitFor(run);
            if (value(table, 0, 2) != (group ? ref.repeat : ref.first) || value(table, 1, 2) ||
                trace->model()->rowCount() != ref.count)
                qFatal("Trace mismatch for %s in group %d", ref.name, group);
        }
    }
    circuit->setCurrentIndex(0);
    check(!table->isVisible() && trace->model()->rowCount() == 0, "Stale timing result");
    run->click();
    waitFor(run);
    check(table->rowCount() == 3 && value(table, 2, 2) == 0, "Current design omitted");
    run->click();
    get<QPushButton>(dialog, "experimentCancel")->click();
    waitFor(run);
    check(!table->isVisible() && trace->model()->rowCount() == 0, "Canceled replay displayed a result");
}

void checkReroutedPins(QWidget *parent)
{
    // Route PI31 through four identity LUTs to PO31, then introduce a
    // timing error. The saved port labels still cover just PI0 and PO0.
    auto bits = blankArray32();
    const auto &pins = array32().controls;
    for (int bank = 0; bank < 4; ++bank) {
        const auto lut = QString("L%1_0_").arg(bank);
        setBit(bits, pins.indexOf(lut + "cfg1"), true);
        setBit(bits, pins.indexOf(lut + "cfg3"), true);
        routeArray32(bits, bank, bank ? 0 : 31, 0);
        routeArray32(bits, bank, bank ? 0 : 31, 1);
    }
    routeArray32(bits, 4, 0, 31);
    alignArray32Delays(bits);
    setBit(bits, pins.indexOf("L0_0_A0_0"), false);
    setBit(bits, pins.indexOf("L0_0_A1_0"), false);
    showArray32Experiments(parent, bits, {"a"}, {"y"});
    auto *dialog = get<QDialog>(parent, "arrayExperiments");
    waitFor(get<QPushButton>(dialog, "timingRun"));
    auto *summary = get<QTableWidget>(dialog, "timingSummary");
    check(value(summary, 1, 2) == 0 && value(summary, 2, 2) > 0, "Edited path timing error missed");
    const auto comparison = summary->item(2, 2)->text() + " → " + summary->item(1, 2)->text();
    check(value(summary, 0, 2) != value(summary, 2, 2) &&
              get<QLabel>(dialog, "timingResult")->text().contains(comparison),
          "Alignment summary did not compare against the edited configuration");
    get<QPushButton>(dialog, "experimentCopy")->click();
    check(QApplication::clipboard()->text().contains(comparison), "Copied the wrong timing comparison");
    auto *trace = get<QTableView>(dialog, "timingDetails")->model();
    const int row = int(value(summary, 2, 4));
    const auto word = [&](int col) { return trace->index(row, col).data().toString().toUInt(nullptr, 16); };
    check(((word(3) ^ word(6)) & (1u << 31)) != 0, "Rerouted PO31 missing from timing comparison");
    get<QCheckBox>(dialog, "timingErrorsOnly")->click();
    auto *status = get<QLabel>(dialog, "timingFrameStatus");
    check(!status->text().isEmpty(), "Missing frame details for filtered mismatches");
    get<QComboBox>(dialog, "timingCircuit")->setCurrentIndex(1);
    check(status->text().isEmpty() && status->toolTip().isEmpty() && trace->rowCount() == 0,
          "Changing circuits kept a previous mismatch in the filtered trace");
    dialog->reject();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void checkScale(QDialog *dialog)
{
    get<QTabWidget>(dialog, "experimentTabs")->setCurrentIndex(1);
    auto *mode = get<QComboBox>(dialog, "routingMode");
    auto *circuit = get<QComboBox>(dialog, "routingCircuit");
    auto *batch = get<QSpinBox>(dialog, "routingBatch");
    auto *run = get<QPushButton>(dialog, "routingRun");
    auto *table = get<QTableWidget>(dialog, "routingSummary");
    auto *rows = get<QTableWidget>(dialog, "routingDetails");
    auto replay = [&] {
        run->click();
        waitFor(run);
        if (!table->isVisible())
            qFatal("Routing replay failed: %s", qPrintable(get<QLabel>(dialog, "routingResult")->text()));
    };
    check(!batch->isVisible() && circuit->count() == 20 && circuit->currentData() == "c432",
          "Missing single-pass designs");
    replay();
    check(value(table, 0, 5) == 1110 && value(table, 1, 5) == 1073 && rows->rowCount() == 75,
          "Wrong c432 crossing counts");
    capture(dialog, "experiment-single");
    auto *copy = get<QPushButton>(dialog, "experimentCopy");
    copy->click();
    const auto markdown = QApplication::clipboard()->text();
    check(markdown.contains("c432") && markdown.contains("| --- |") && markdown.contains("SHA-256"),
          "Markdown report missing experiment metadata");
    mode->setCurrentIndex(2);
    check(!copy->isEnabled() && !table->isVisible() && circuit->currentData() == "c432",
          "Remap kept stale results or changed the input");
    replay();
    check(value(table, 0, 5) == 1110 && value(table, 1, 5) > 0 && rows->rowCount() == 75,
          "No live reroute statistics");
    capture(dialog, "experiment-remap");
    mode->setCurrentIndex(1);
    check(batch->isVisible() && circuit->count() == 9 && !table->isVisible(), "Wrong schedule controls");
    circuit->setCurrentIndex(circuit->findData("sqrt"));
    batch->setValue(4096);
    replay();
    check(rows->rowCount() == 8 && value(table, 0, 2) == 82 && value(table, 1, 2) == 7 &&
              value(table, 0, 4) - value(table, 1, 4) == -7505920,
          "Wrong sqrt transfer cost");
    capture(dialog, "experiment-packed");
    batch->setValue(3884);
    check(table->isVisible() && rows->rowCount() == 8 && value(table, 0, 4) > value(table, 1, 4),
          "Missed live sqrt transfer threshold");
    batch->setValue(3885);
    check(value(table, 0, 4) < value(table, 1, 4), "Incorrect transfer crossover point");
    batch->setValue(1000000);
    const auto estimate = value(table, 1, 4);
    replay();
    check(estimate == value(table, 1, 4) && estimate > 2147483647LL, "Large transfer count truncated");
}
} // namespace

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    QTemporaryDir work;
    check(work.isValid(), "Missing temporary settings directory");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    UiScale::initialize();
    QWidget parent;
    parent.show();
    checkReroutedPins(&parent);
    const auto &p = array32().programs;
    for (const auto &program : p) {
        if (program.name != "c17")
            continue;
        showArray32Experiments(&parent, program.matched, program.inputs, program.outputs);
        auto *dialog = get<QDialog>(&parent, "arrayExperiments");
        checkTiming(dialog);
        checkScale(dialog);
        dialog->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        check(!parent.findChild<QDialog *>("arrayExperiments"), "Dialog not released");
        return 0;
    }
    qFatal("Missing c17");
}
