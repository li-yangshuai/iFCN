#include "Array32Editor.h"
#include "molecular/Array32Compiler.h"
#include "molecular/Array32Logic.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/DesignFile.h"

#include <QAction>
#include <QApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QProgressBar>
#include <QSettings>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <stdexcept>

using namespace mol::fpga;

namespace
{
constexpr int maxSource = 1024 * 1024;
const QString directoryKey = QStringLiteral("array32/verilogDirectory");

struct CompileJob {
    std::atomic_int percent{0};
    ArrayCompilation result;
    QString error;
};
} // namespace

void Array32Editor::chooseVerilog()
{
    if (canceled)
        return;
    auto *files = new QFileDialog(this, tr("Compile Verilog"),
                                  UiScale::settings().value(directoryKey, QDir::currentPath()).toString(),
                                  tr("Combinational Verilog (*.v *.sv)"));
    files->setObjectName("arrayCompileSource");
    files->setAttribute(Qt::WA_DeleteOnClose);
    files->setFileMode(QFileDialog::ExistingFile);
    files->setLabelText(QFileDialog::Accept, tr("Compile"));
    connect(files, &QFileDialog::fileSelected, this, &Array32Editor::compileVerilog);
    files->open();
}

void Array32Editor::compileVerilog(const QString &path)
{
    if (!path.isEmpty())
        startCompilation(path, {});
}

void Array32Editor::compileDraft(const QByteArray &rtl)
{
    startCompilation({}, rtl);
}

void Array32Editor::startCompilation(const QString &path, const QByteArray &draft)
{
    if (canceled)
        return;

    commitInputs();
    QString name = QStringLiteral("ChatFCN.v");
    if (!path.isEmpty()) {
        const QFileInfo source(path);
        UiScale::settings().setValue(directoryKey, source.absolutePath());
        name = source.fileName();
    }
    compileAction->setEnabled(false);
    compileProgress->setValue(0);
    compileProgress->show();
    cancelCompile->setEnabled(true);
    cancelCompile->show();
    portMap->hide();
    status->setText(tr("Compiling %1…").arg(name));
    status->setToolTip(tr("Editing the design cancels compilation."));

    // The worker owns a snapshot of the request. No widgets or editor state
    // are accessed outside the GUI thread, even if the tab closes mid-run.
    canceled = std::make_shared<std::atomic_bool>(false);
    const auto job = std::make_shared<CompileJob>();
    // In-memory drafts always use the built-in Verilog parser.
    const bool yosys = !path.isEmpty() && useYosys->isChecked();
    auto *worker = QThread::create([job, path, draft, stop = canceled, mode = policy, yosys] {
        try {
            QByteArray rtl = draft;
            if (!path.isEmpty()) {
                QFile file(path);
                if (!DesignFile::isVerilog(path) || !QFileInfo(path).isFile()) {
                    job->error = tr("Choose a .v or .sv file with one combinational module.");
                    return;
                }
                if (!file.open(QIODevice::ReadOnly)) {
                    job->error = file.errorString();
                    return;
                }
                rtl = file.read(maxSource + 1);
                if (file.error() != QFileDevice::NoError) {
                    job->error = file.errorString();
                    return;
                }
                if (rtl.size() > maxSource || !file.atEnd()) {
                    job->error = tr("The Verilog source exceeds 1 MiB.");
                    return;
                }
            }
            job->result = compileArray32(
                rtl, stop.get(), [job](int value) { job->percent.store(qBound(0, value, 100)); }, mode, yosys,
                path.endsWith(".sv", Qt::CaseInsensitive));
        } catch (const std::exception &e) {
            const QString details = QString::fromUtf8(e.what());
            if (details.startsWith("Verilog line ") && details.contains(": ")) {
                const auto reason = details.section(": ", 1).toUtf8();
                job->error =
                    tr("Verilog line %1: %2").arg(details.section(": ", 0, 0).mid(13), tr(reason.constData()));
            } else {
                job->error = tr(e.what());
            }
        }
    });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this, job] {
        const auto value = job->percent.load();
        compileProgress->setValue(value);
        if (canceled->load())
            return;
        if (value >= 70)
            status->setText(tr("Verifying output frames…"));
        else if (value >= 40)
            status->setText(tr("Checking static logic…"));
        else if (value >= 10)
            status->setText(tr("Placing LUTs and routing switches…"));
    });
    timer->start(75);
    connect(worker, &QThread::finished, this, [this, job, name, timer] {
        timer->stop();
        timer->deleteLater();
        const bool stopped = canceled->load();
        canceled.reset();
        compileProgress->hide();
        cancelCompile->hide();
        compileAction->setEnabled(true);
        if (stopped || !job->error.isEmpty()) {
            updateReport();
            const auto message = stopped ? tr("Compilation canceled. The current design was kept.")
                                         : tr("Could not compile %1. The current design was kept.").arg(name);
            status->setText(message);
            status->setToolTip(stopped ? message : message + "\n" + job->error);
            if (!stopped && isVisible())
                error(status->toolTip());
            emit compilationFinished(false);
            return;
        }
        auto result = std::make_shared<ArrayCompilation>(std::move(job->result));
        Document next;
        next.bits = result->bits;
        next.sourceFile = name;
        next.inputNames = result->inputs;
        next.outputNames = result->outputs;
        next.verified = result;
        commit(next, tr("Compile %1").arg(name));
        showView(false);
        fit();
        emit compilationFinished(true);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(qApp, &QCoreApplication::aboutToQuit, worker, [worker, stop = canceled] {
        stop->store(true);
        worker->wait();
    });
    worker->start();
}

void Array32Editor::updateReport()
{
    const bool named = !state.inputNames.isEmpty() || !state.outputNames.isEmpty();
    reportAction->setEnabled(named);
    portMap->setVisible(named && !canceled);
    QString text;
    if (const auto &r = state.verified) {
        if (r->vectors == 1)
            text = tr("1 frame passed at cycle %1").arg(array32().latency);
        else {
            const auto passed =
                r->exhaustive ? tr("All %1 frames passed at k + %2") : tr("%1 sampled frames passed at k + %2");
            text = passed.arg(QLocale().toString(r->vectors)).arg(array32().latency);
        }
        text += "\n" + (r->mode == MappingMode::Optimized     ? tr("Reduce crossings (VNS)")
                        : r->mode == MappingMode::LegalSearch ? tr("Search for a legal placement")
                                                              : tr("Keep fixed order"));
        if (r->yosys)
            text += " · Yosys + ABC";
        text +=
            "\n" + tr("LUTs   Logic %1 · Relay %2 · Constant %3").arg(r->luts).arg(r->relays).arg(r->constants);
        text += "\n" + tr("Switches %1 · Crossovers used %2").arg(r->switches).arg(r->crossings);
        text += "\n" + tr("Distinct-signal crossings   %1").arg(r->simultaneous);
    } else if (!state.sourceFile.isEmpty()) {
        text = tr("Port names retained. No current verification.");
    }
    verification->setText(text);
    verification->setVisible(!text.isEmpty());
    verification->setToolTip(
        state.verified ? tr("For each input frame k, the compiler checked all outputs at cycle k + %1 "
                            "against the Verilog logic. The hexadecimal output is static.")
                             .arg(array32().latency)
                       : QString());
}

void Array32Editor::showPortMap()
{
    QDialog dialog(this);
    dialog.setObjectName("arrayPortDialog");
    dialog.setWindowTitle(tr("FPGA Port Map"));
    auto *layout = new QVBoxLayout(&dialog);
    auto note = [&](const QString &text) {
        auto *label = new QLabel(text);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(label);
    };
    if (!verification->text().isEmpty())
        note(verification->text());
    note(tr("Routing can reorder inputs. Use this physical order for hexadecimal values. "
            "PI0 and PO0 are the least significant bits."));
    auto *table = new QTableWidget(state.inputNames.size() + state.outputNames.size(), 3);
    table->setObjectName("arrayPortTable");
    table->setHorizontalHeaderLabels({tr("Pin"), tr("Signal"), tr("Static value")});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    int row = 0;
    const auto addRows = [&](const QString &prefix, const QStringList &names, quint32 word) {
        for (int i = 0; i < names.size(); ++i, ++row) {
            table->setItem(row, 0, new QTableWidgetItem(prefix + QString::number(i)));
            auto *name = new QTableWidgetItem(names[i]);
            name->setToolTip(names[i]);
            table->setItem(row, 1, name);
            auto *value = new QTableWidgetItem(QString::number((word >> i) & 1u));
            value->setTextAlignment(Qt::AlignCenter);
            table->setItem(row, 2, value);
        }
    };
    addRows("PI", state.inputNames, state.inputs);
    addRows("PO", state.outputNames, evaluateArray32(state.bits, state.inputs));
    layout->addWidget(table, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(UiScale::windowSize(this, {500, qMin(580, 240 + row * 30)}));
    dialog.exec();
}
