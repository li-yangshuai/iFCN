#include "ComparisonJob.h"
#include "Db17Model.h"
#include <QNetworkAccessManager>
#include "MolecularEditor.h"
#include "MolecularCanvas.h"
#include "ui/UiScale.h"
#include "ui/widgets/DesktopTray.h"
#include "ui/mainwindow/DesignFile.h"
#include "ui/widgets/VectorModel.h"
#include "ui/widgets/waveformwindow.h"
#include <QComboBox>
#include <QCoreApplication>
#include <QAction>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDirIterator>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <stdexcept>

namespace
{
const auto dbKey = QStringLiteral("molecular/scerpa");

bool developmentBuild()
{
    return QDir(QCoreApplication::applicationDirPath()) == QDir(QStringLiteral(IFCN_PROJECT_BINARY_DIR));
}

QString bundledRouter()
{
    QString name = "ifcn_molecular_pnr";
#ifdef Q_OS_WIN
    name += ".exe";
#endif
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

// Source builds can use an existing virtual environment. Do not resolve symlinks,
// as doing so can move Python out of its virtual environment.
QStringList routerInterpreters()
{
    QStringList result;
    auto add = [&](const QString &path) {
        if (path.isEmpty())
            return;
        const QFileInfo file(QStandardPaths::findExecutable(path));
#ifdef Q_OS_WIN
        if (file.filePath().contains("/Microsoft/WindowsApps/", Qt::CaseInsensitive))
            return; // Microsoft Store alias
#endif
        if (file.isFile() && file.isExecutable())
            result.append(file.absoluteFilePath());
    };
    add(qEnvironmentVariable("IFCN_MOLECULAR_PYTHON"));
    add(UiScale::settings().value("molecular/python").toString());
    if (developmentBuild()) {
        const QDir build(QCoreApplication::applicationDirPath());
#ifdef Q_OS_WIN
        add(build.filePath("molecular-venv/Scripts/python.exe"));
#else
        add(build.filePath("molecular-venv/bin/python3"));
#endif
    }
    add("python3");
    add("python");
    result.removeDuplicates();
    return result;
}

bool validSource(const QString &path)
{
    const QFileInfo file(path);
    return DesignFile::isVerilog(path) && file.isFile() && file.isReadable();
}

QLineEdit *choosePath(QDialog &dlg, QFormLayout *form, const QString &label, const QString &current,
                      bool directory = false, QPushButton **browseButton = nullptr)
{
    auto *row = new QHBoxLayout;
    auto *field = new QLineEdit(current);
    field->setClearButtonEnabled(true);
    row->addWidget(field);
    auto *browse = new QPushButton(QObject::tr("Browse…"));
    browse->setAutoDefault(false);
    if (browseButton)
        *browseButton = browse;
    row->addWidget(browse);
    form->addRow(label, row);
    QObject::connect(browse, &QPushButton::clicked, &dlg, [=, &dlg] {
        const auto path = directory ? QFileDialog::getExistingDirectory(&dlg, label, field->text())
                                    : QFileDialog::getOpenFileName(&dlg, label, field->text(),
                                                                   QObject::tr("Verilog source (*.v *.sv)"));
        if (!path.isEmpty())
            field->setText(path);
    });
    return field;
}

QLabel *hint(const QString &text)
{
    auto *label = new QLabel(text);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

QDialogButtonBox *dialogActions(QDialog &dialog, QVBoxLayout *layout, const QString &name)
{
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(name);
    ok->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addWidget(buttons);
    return buttons;
}

struct Run {
    std::atomic_int percent{0};
    std::unique_ptr<QSaveFile> pending;
    QString path, error, warning;
    MolecularEditor::SampleSummary summary;
};

std::unique_ptr<QSaveFile> stageResult(const mol::Result &result, const mol::Simulation &sim)
{
    const QDir base(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    const auto folder = base.absoluteFilePath("runs/molecular");
    if (!QDir().mkpath(folder))
        throw std::runtime_error(QObject::tr("Cannot create %1").arg(folder).toStdString());
    const auto name = QDateTime::currentDateTime().toString("'DB17_'yyyyMMdd_HHmmss_zzz") + "_" +
                      QUuid::createUuid().toString(QUuid::Id128).left(8) + ".rst";
    const QString path = QDir(folder).absoluteFilePath(name);
    auto file = std::make_unique<QSaveFile>(path);
    if (!file->open(QIODevice::WriteOnly))
        throw std::runtime_error(file->errorString().toStdString());
    if (result.outputs.isEmpty())
        throw std::runtime_error("No molecular outputs.");
    const int count = result.outputs.first().first.size();
    QTextStream out(file.get());
    out.setCodec("UTF-8");
    out.setLocale(QLocale::c());
    out.setRealNumberPrecision(16);
    out << "molecular_model=DB17\nsteps_per_cycle=28\nhold_step=" << sim.holdStep << "\nload=" << sim.load
        << "\nmolecules=" << result.molecules << "\nmax_residual=" << result.maxResidual
        << "\nnumber_samples=" << count
        << "\nnumber_of_traces=" << sim.inputs.size() + 3 * result.outputs.size() << '\n';
    auto trace = [&](QString label, int kind, auto sample) {
        label.replace('\n', ' ').replace('\r', ' ');
        out << "[TRACE]\ndata_labels=" << label << "\ntrace_function=" << kind << "\n[TRACE_DATA]\n";
        for (int i = 0; i < count; ++i)
            out << sample(i) << ((i + 1) % 128 ? ' ' : '\n');
        out << "\n[#TRACE_DATA]\n[#TRACE]\n";
    };
    for (int col = 0; col < sim.inputs.size(); ++col) {
        trace(sim.inputs[col], 1, [&](int i) {
            const int cycle = i / 28;
            return sim.words[cycle < sim.words.size() ? cycle : 0][col] == '1' ? 1 : -1;
        });
    }
    for (auto it = result.outputs.begin(); it != result.outputs.end(); ++it) {
        const int latency = sim.latency.value(it.key());
        const int first = 28 * latency + sim.holdStep - 1;
        const auto &channel = it.value();
        // Keep the last sampled word until the next hold. Raw voltages stay
        // independent of the decoded trace and can be inspected at any step.
        trace(it.key() + QString("  [+%1]").arg(latency), 2, [&](int i) {
            if (i < first || (i - first) / 28 >= channel.bits.size())
                return 0;
            const auto bit = channel.bits.at((i - first) / 28);
            return bit == '1' ? 1 : bit == '0' ? -1 : 0;
        });
        trace(it.key() + " · 1", 4, [&](int i) { return channel.first.at(i); });
        trace(it.key() + " · 2", 4, [&](int i) { return channel.second.at(i); });
    }
    out.flush();
    if (out.status() != QTextStream::Ok)
        throw std::runtime_error(file->errorString().toStdString());
    return file;
}

bool extractRoutingData(const QString &dest, bool bundled)
{
    const QString root = ":/molecular/";
    QDirIterator files(root, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const auto relative = files.next().mid(root.size());
        if (!relative.startsWith("sim7/") && (bundled || !relative.startsWith("pnr/")))
            continue;
        const auto target = dest + "/" + relative;
        if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(root + relative, target))
            return false;
    }
    return true;
}
} // namespace

bool MolecularEditor::configureModels(QWidget *parent, ModelUse use)
{
    const bool forRun = use != ModelUse::Preferences;
    const bool live = use == ModelUse::LiveScerpa;
    auto validSelection = [live](const QString &root) {
        return mol::validDb17(root) && (!live || QFileInfo(QDir(root).filePath("SCERPA.m")).isFile());
    };
    const auto current = db17::Job::database();
    if (forRun && validSelection(current)) return true;
    const auto cache = db17::cacheRoot();
    const bool fetch = use == ModelUse::ChargeTables && (current.isEmpty() || current == cache);
    if (fetch) {
        QNetworkAccessManager network;
        const auto result = db17::fetchTables(parent, cache, network);
        if (result == db17::FetchResult::Cancelled) return false;
        if (result == db17::FetchResult::Ready) return true;
    }

    QDialog dlg(parent);
    dlg.setObjectName("molecularModels");
    dlg.setWindowTitle(tr("Molecular Models"));
    auto *layout = new QVBoxLayout(&dlg);
    if (fetch)
        layout->addWidget(hint(UiScale::bilingual(
            "Could not download or verify DB17. Select a local copy or try again later.",
            "无法下载或校验 DB17，请选择本地副本或稍后重试。")));
    layout->addWidget(hint(live ? UiScale::bilingual(
        "Running SCERPA requires the full extracted SCERPA 4 folder containing SCERPA.m.",
        "现场重算需要包含 SCERPA.m 的完整 SCERPA 4 解压目录。") : UiScale::bilingual(
        "Simulation needs the DB17 charge tables from SCERPA. Extract the archive and select the SCERPA folder, Database or 17.ideal_zwitterionic.",
        "仿真需要 SCERPA 提供的 DB17 电荷数据。解压后，请选择 SCERPA 根目录、Database 或 17.ideal_zwitterionic 目录。")));
    auto *link = new QLabel(QStringLiteral(
        "<a href=\"https://github.com/vlsi-nanocomputing/SCERPA/archive/f2e21800bc2ea3571901d20fae467e22d909a36c.zip\">%1</a>")
        .arg(UiScale::bilingual("Download SCERPA 4 from the authors (ZIP)", "从作者的仓库下载 SCERPA 4（ZIP）")));
    link->setOpenExternalLinks(true);
    layout->addWidget(link);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *data = choosePath(dlg, form, tr("SCERPA folder"), current, true);
    data->setObjectName("scerpaFolder");
    auto *status = hint({});
    layout->addWidget(status);
    auto *buttons = dialogActions(dlg, layout, forRun ? UiScale::bilingual("Save and run", "保存并运行") : tr("Save"));
    auto validate = [=] {
        const auto root = db17::Job::modelRoot(data->text());
        const bool valid = validSelection(root);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid || (!forRun && root.isEmpty()));
        status->setText(root.isEmpty() ? QString() : valid
            ? UiScale::bilingual("DB17 charge tables verified.", "DB17 电荷数据校验通过。")
            : live ? UiScale::bilingual("Select the full SCERPA 4 folder.", "请选择完整的 SCERPA 4 目录。")
            : UiScale::bilingual("Missing or invalid DB17 files. Check the extracted folder.",
                                 "找不到完整且校验正确的 DB17 数据，请检查解压目录。"));
    };
    connect(data, &QLineEdit::textChanged, &dlg, validate);
    validate();
    dlg.resize(UiScale::windowSize(&dlg, {570, 200}));
    if (dlg.exec() != QDialog::Accepted)
        return false;
    const auto selectedRoot = db17::Job::modelRoot(data->text());
    UiScale::settings().setValue(dbKey, selectedRoot == db17::cacheRoot() ? QString() : selectedRoot);
    return true;
}

void MolecularEditor::simulationSetup()
{
    if (progress)
        return;
    if (!rules.errors.isEmpty())
        return showRules();
    QDialog dlg(this);
    dlg.setObjectName("molecularSetup");
    dlg.setWindowTitle(tr("Molecular Simulation · DB17"));
    auto *layout = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *data = choosePath(dlg, form, tr("SCERPA folder"), db17::Job::database(), true);
    data->setPlaceholderText(tr("Select a local SCERPA or DB17 directory"));
    auto *params = new QHBoxLayout;
    auto *load = new QSpinBox;
    load->setRange(0, 64);
    load->setValue(state.sim.load);
    load->setObjectName("molecularLoad");
    load->setSuffix(tr(" sites per lane"));
    params->addWidget(load);
    params->addSpacing(15);
    params->addWidget(new QLabel(tr("Hold step")));
    auto *hold = new QSpinBox;
    hold->setRange(1, 28);
    hold->setSuffix(" / 28");
    hold->setValue(state.sim.holdStep);
    params->addWidget(hold);
    params->addStretch();
    form->addRow(tr("Output load"), params);
    QVector<QSpinBox *> outputDelays;
    if (rules.latency.isEmpty()) {
        layout->addWidget(
            hint(tr("Set the delay of each output in cycles for this custom layout.")));
        auto *delays = new QTableWidget(rules.outputs.size(), 2);
        delays->setHorizontalHeaderLabels({tr("Output"), tr("Latency")});
        delays->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        for (int i = 0; i < rules.outputs.size(); ++i) {
            auto *cell = new QTableWidgetItem(rules.outputs[i]);
            cell->setFlags(Qt::ItemIsEnabled);
            delays->setItem(i, 0, cell);
            auto *delay = new QSpinBox;
            delay->setRange(-1, 1000000);
            delay->setSpecialValueText(tr("Set delay"));
            delay->setValue(state.sim.latency.value(rules.outputs[i], -1));
            delays->setCellWidget(i, 1, delay);
            outputDelays.append(delay);
        }
        layout->addWidget(delays);
    }
    layout->addWidget(hint(tr("Each column drives one 28-step cycle. Click a bit to toggle it. The last cycles "
                              "drain the pipeline using the first vector.")));
    VectorModel model;
    model.setInputs(state.sim.inputs.toVector());
    QVector<QByteArray> words;
    for (const auto &w : state.sim.words)
        words.append(w.toLatin1());
    model.replaceVectors(words);
    auto *table = new QTableView;
    table->setObjectName("molecularVectors");
    table->setModel(&model);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setDefaultSectionSize(48);
    table->setColumnWidth(0, 115);
    table->setColumnWidth(1, 65);
    table->setAlternatingRowColors(true);
    connect(table, &QTableView::clicked, &model, [&](const QModelIndex &index) {
        if (index.column() >= 2)
            model.setData(index, index.data() == "0" ? "1" : "0");
    });
    layout->addWidget(table, 1);
    auto *controls = new QHBoxLayout;
    auto *fill = new QPushButton(tr("All Combinations"));
    fill->setToolTip(tr("Enumerate up to 10 unlocked inputs."));
    connect(fill, &QPushButton::clicked, &model, &VectorModel::fillCombinations);
    auto allowFill = [&] {
        int count = 0;
        for (int i = 0; i < model.rowCount(); ++i)
            if (!model.locked(i))
                ++count;
        fill->setEnabled(count <= 10);
    };
    connect(&model, &VectorModel::dataChanged, &dlg, allowFill);
    allowFill();
    auto *append = new QPushButton(tr("Add Cycle"));
    auto *erase = new QPushButton(tr("Remove Cycle"));
    connect(append, &QPushButton::clicked, &model, [&] {
        model.insertVectors(model.vectorCount(), {model.vectors().last()});
        table->scrollTo(model.index(0, model.columnCount() - 1));
    });
    connect(erase, &QPushButton::clicked, &model, [&] {
        if (model.vectorCount() > 1)
            model.removeVector(table->currentIndex().column() >= 2 ? table->currentIndex().column() - 2
                                                                   : model.vectorCount() - 1);
    });
    controls->addWidget(fill);
    controls->addWidget(append);
    controls->addWidget(erase);
    controls->addStretch();
    layout->addLayout(controls);
    auto *buttons = dialogActions(dlg, layout, tr("Run Simulation"));
    bool run = true;
    auto *apply = buttons->addButton(tr("Apply Only"), QDialogButtonBox::ActionRole);
    if (!outputDelays.isEmpty()) {
        // Keep the vector edits in the dialog until all manual delays are set.
        auto *start = buttons->button(QDialogButtonBox::Ok);
        auto updateActions = [outputDelays, start, apply] {
            const bool ready = std::all_of(outputDelays.cbegin(), outputDelays.cend(),
                                           [](QSpinBox *delay) { return delay->value() >= 0; });
            for (auto *button : {start, apply}) {
                button->setEnabled(ready);
                button->setToolTip(ready ? QString() : tr("Enter all output delays in cycles."));
            }
        };
        for (auto *delay : qAsConst(outputDelays))
            connect(delay, QOverload<int>::of(&QSpinBox::valueChanged), &dlg, updateActions);
        updateActions();
    }
    connect(apply, &QPushButton::clicked, &dlg, [&] {
        run = false;
        dlg.accept();
    });
    dlg.resize(UiScale::windowSize(&dlg, {740, outputDelays.isEmpty() ? 430 : 580}));
    if (dlg.exec() != QDialog::Accepted)
        return;
    auto next = state;
    auto &sim = next.sim;
    sim.load = load->value();
    sim.holdStep = hold->value();
    for (int i = 0; i < outputDelays.size(); ++i)
        sim.latency[rules.outputs[i]] = outputDelays[i]->value();
    sim.words.clear();
    for (const auto &w : model.vectors())
        sim.words.append(QString::fromLatin1(w));
    if (sim.words != state.sim.words)
        next.customWords = true;
    if (sim.words != state.sim.words || sim.load != state.sim.load || sim.holdStep != state.sim.holdStep ||
        sim.latency != state.sim.latency)
        commit(next, tr("Simulation settings"));
    const auto selectedRoot = db17::Job::modelRoot(data->text());
    UiScale::settings().setValue(dbKey, selectedRoot == db17::cacheRoot() ? QString() : selectedRoot);
    if (run)
        runSimulation();
}

void MolecularEditor::beginOperation(const QString &title)
{
    cancelled = std::make_shared<std::atomic_bool>(false);
    progress = new QProgressDialog(title, tr("Cancel"), 0, 0, this);
    progress->setWindowTitle(title);
    progress->setWindowModality(Qt::WindowModal);
    progress->setAutoClose(false);
    progress->setMinimumDuration(0);
    connect(progress, &QProgressDialog::canceled, this, [this] {
        cancelled->store(true);
        if (router) {
            router->closeWriteChannel();
            QTimer::singleShot(3000, router, &QProcess::kill);
        }
    });
    DesktopTray::beginTask(progress);
    progress->show();
    showStatus(title);
}

void MolecularEditor::endOperation(const QString &error)
{
    const bool aborted = cancelled->load();
    DesktopTray::endTask(progress, !aborted && error.isEmpty());
    progress->hide();
    progress->deleteLater();
    progress = nullptr;
    if (aborted)
        showStatus(tr("Canceled"));
    else if (!error.isEmpty())
        DesktopTray::whenVisible(this, [this, error] { reportError(error); });
    emit calculationFinished(!aborted && error.isEmpty());
}

void MolecularEditor::runSimulation()
{
    if (progress)
        return;
    if (!rules.errors.isEmpty())
        return showRules();
    if (!configureModels(this, ModelUse::ChargeTables))
        return;
    auto sim = state.sim;
    sim.database = db17::Job::database();
    beginOperation(tr("DB17 · Solving molecular voltages"));
    auto run = std::make_shared<Run>();
    auto *thread = QThread::create([run, design = state.design, sim, stop = cancelled, owner = this->thread()] {
        try {
            auto res = mol::simulate(design, sim, [&](int done, int total) {
                run->percent.store(total > 0 ? int(99LL * done / total) : 0);
                return !stop->load();
            });
            auto &summary = run->summary;
            summary.maxResidual = res.maxResidual;
            for (const auto &trace : qAsConst(res.outputs)) {
                summary.samples += trace.bits.size();
                summary.indeterminate += trace.bits.count('X');
            }
            if (!stop->load() && !design.tiles.isEmpty()) {
                const auto digital = mol::evaluate(design, sim.inputs, sim.words);
                int output = 0;
                for (auto it = digital.begin(); it != digital.end(); ++it) {
                    ++output;
                    const auto actual = res.outputs.value(it.key()).bits;
                    for (int i = 0; i < it.value().size(); ++i) {
                        if (actual.at(i) == it.value().at(i)) continue;
                        ++summary.differences;
                        if (!summary.firstVector || i + 1 < summary.firstVector) {
                            summary.firstVector = i + 1;
                            summary.firstOutput = output;
                            summary.expected = it.value().at(i);
                            summary.observed = actual.at(i);
                        }
                    }
                }
                if (summary.differences)
                    run->warning = tr("%1 sampled outputs differ from the digital result or have disagreeing "
                                      "lanes. Check the hold step and load.")
                                       .arg(summary.differences);
            }
            if (!stop->load()) {
                run->pending = stageResult(res, sim);
                run->pending->moveToThread(owner);
            }
        } catch (const std::exception &e) {
            run->error = QString::fromUtf8(e.what());
        }
    });
    auto *timer = new QTimer(progress);
    progress->setRange(0, 100);
    connect(timer, &QTimer::timeout, progress, [run, dialog = progress] {
        if (!dialog->wasCanceled())
            dialog->setValue(run->percent.load());
    });
    timer->start(100);
    connect(thread, &QThread::finished, this, [this, run, timer, startRevision = revision] {
        timer->stop();
        if (revision != startRevision)
            cancelled->store(true);
        // Publish only after accepting the worker result. Destruction of an
        // uncommitted QSaveFile discards only this run's temporary file.
        if (run->pending && !cancelled->load() && run->error.isEmpty()) {
            run->path = run->pending->fileName();
            if (!run->pending->commit())
                run->error = run->pending->errorString();
        }
        run->pending.reset();
        if (run->error.isEmpty() && !cancelled->load()) {
            sampled = run->summary;
            resultPath = run->path;
            lastWave->setEnabled(true);
            showStatus(resultPath);
            emit molecularDesignChanged();
            DesktopTray::whenVisible(this, [this, run] {
                // A background notification can outlive this document or run.
                if (resultPath != run->path)
                    return;
                openWaveform(run->path);
                if (!run->warning.isEmpty())
                    reportError(run->warning);
            });
        }
        endOperation(run->error);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void MolecularEditor::openWaveform(const QString &path)
{
    WaveformWindow::openStandalone(path);
}

void MolecularEditor::placementDialog()
{
    if (progress)
        return;
    QDialog dlg(this);
    dlg.setObjectName("molecularRouteSetup");
    dlg.setWindowTitle(tr("SIM(7) · Place & Route"));
    auto *layout = new QVBoxLayout(&dlg);
    layout->setSpacing(UiScale::px(14));
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(UiScale::px(10));
    layout->addLayout(form);
    auto *cases = new QComboBox;
    cases->setObjectName("routeCircuit");
    cases->addItem(tr("Verilog source"), QString());
    cases->addItem(tr("3-input AND"), "and3");
    cases->addItem(tr("NAND pair"), "nand_pair");
    cases->addItem(tr("2:1 multiplexer"), "mux2");
    cases->addItem(tr("Cascaded multiplexers"), "mux_cascade");
    cases->addItem(tr("Full adder"), "full_adder");
    cases->addItem(tr("4-bit carry chain"), "carry4");
    form->addRow(tr("Circuit"), cases);
    QPushButton *browse;
    auto *path = choosePath(dlg, form, tr("Verilog file"), {}, false, &browse);
    path->setObjectName("routeSource");
    browse->setObjectName("routeBrowse");
    auto *time = new QSpinBox;
    time->setObjectName("routeSeconds");
    time->setRange(1, 3600);
    time->setValue(10);
    time->setSuffix(" s");
    form->addRow(tr("Search budget"), time);
    layout->addWidget(hint(tr("Single layer · Four clock phases · Synchronous inputs")));
    layout->addWidget(hint(tr("Only a verified layout replaces the canvas. Use Undo to restore your design.")));
    auto *start = dialogActions(dlg, layout, tr("Place && Route"))->button(QDialogButtonBox::Ok);
    auto validate = [=] {
        const bool fromFile = cases->currentIndex() == 0;
        path->setEnabled(fromFile);
        browse->setEnabled(fromFile);
        path->setPlaceholderText(fromFile ? tr("Choose a scalar combinational module") : tr("Built-in circuit"));
        start->setDefault(true);
        start->setEnabled(!fromFile || validSource(path->text().trimmed()));
    };
    connect(cases, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, validate);
    connect(path, &QLineEdit::textChanged, &dlg, validate);
    validate();
    dlg.resize(UiScale::windowSize(&dlg, {540, 235}));
    if (dlg.exec() != QDialog::Accepted)
        return;
    const bool user = cases->currentIndex() == 0;
    runPlacement(user ? path->text().trimmed() : cases->currentData().toString(), user, time->value());
}

void MolecularEditor::runPlacement(const QString &source, bool verilog, int seconds)
{
    startPlacement(source, verilog, seconds, nullptr);
}

void MolecularEditor::routeDraft(const QByteArray &rtl)
{
    startPlacement({}, true, 8, &rtl);
}

void MolecularEditor::startPlacement(QString source, bool verilog, int seconds, const QByteArray *draft)
{
    if (progress)
        return;
    if (verilog && !draft && !validSource(source))
        return reportError(tr("Choose a Verilog source file."));
    const auto binary = bundledRouter();
    const bool bundled = QFileInfo(binary).isFile();
    auto programs = std::make_shared<QStringList>(bundled ? QStringList{binary} : routerInterpreters());
    const auto unavailable = tr("The SIM(7) router is unavailable. Reinstall the full iFCN package. "
                                "Source builds require Python 3.10+ with OR-Tools.");
    if (programs->isEmpty())
        return reportError(unavailable);
    routingDir = std::make_unique<QTemporaryDir>();
    if (!routingDir->isValid() || !extractRoutingData(routingDir->path(), bundled)) {
        routingDir.reset();
        return reportError(tr("Could not prepare the SIM(7) routing tools."));
    }
    if (draft) {
        source = routingDir->filePath("ChatFCN.v");
        try {
            persist(source, *draft);
        } catch (const std::exception &) {
            routingDir.reset();
            return reportError(tr("Could not prepare the SIM(7) routing tools."));
        }
    }
    auto *process = new QProcess(this);
    router = process;
    const auto out = routingDir->filePath("design.qll");
    process->setWorkingDirectory(routingDir->path());
    // The Windows LGD backend sets PYTHONHOME to its own MSYS2 runtime.
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("IFCN_CHATFCN_API_KEY");
    env.remove("OPENAI_API_KEY");
    env.remove("PYTHONHOME");
    env.remove("PYTHONPATH");
    env.insert("IFCN_ROUTER_WATCH_STDIN", "1");
    process->setProcessEnvironment(env);
    QStringList args;
    if (!bundled)
        args << "-B" << "pnr/run.py";
    args << "--library" << "sim7" << "--output" << out << "--seconds" << QString::number(seconds)
         << (verilog ? "--verilog" : "--case") << (verilog ? QFileInfo(source).absoluteFilePath() : source);
    auto launch = [process, programs, args] { process->start(programs->takeFirst(), args); };
    beginOperation(tr("SIM(7) · Placing, routing and verifying"));
    auto done = [this, process, out, programs, launch, unavailable, startRevision = revision](int code) {
        if (router != process)
            return;
        if (revision != startRevision)
            cancelled->store(true);
        // EX_CONFIG means the interpreter lacks the solver. Never retry a failed circuit.
        const bool missing = code == 78 || process->error() == QProcess::FailedToStart;
        if (!cancelled->load() && missing && !programs->isEmpty()) {
            process->readAllStandardError();
            process->readAllStandardOutput();
            launch();
            return;
        }
        router = nullptr;
        process->deleteLater();
        QString error;
        if (!cancelled->load()) {
            const auto log = process->readAllStandardOutput().trimmed();
            const auto json = QJsonDocument::fromJson(log.mid(log.lastIndexOf('\n') + 1)).object();
            QFile file(out);
            if (code != 0 || json.isEmpty() || !file.open(QIODevice::ReadOnly)) {
                error = missing ? unavailable : QString::fromUtf8(process->readAllStandardError()).trimmed();
                if (error.isEmpty())
                    error = tr("The SIM(7) router returned no valid layout. %1").arg(process->errorString());
            } else {
                try {
                    Document next;
                    next.design = mol::readQll(file.readAll());
                    const auto report = mol::check(next.design);
                    if (!report.errors.isEmpty())
                        throw std::runtime_error(report.errors.join("\n").toStdString());
                    const auto latency = json["latency"].toObject();
                    for (const auto &name : report.outputs) {
                        if (latency.value(name).toInt(-1) != report.latency.value(name, -2))
                            throw std::runtime_error("SIM(7) output timing verification failed.");
                    }
                    sync(next, report);
                    commit(next, tr("Place && Route"));
                    selectTool->trigger();
                    canvas->fit();
                    showStatus(tr("%1 · %2 tiles · %3 digital vectors verified · %4")
                                   .arg(json["name"].toString())
                                   .arg(next.design.tiles.size())
                                   .arg(json["vectors"].toInt())
                                   .arg(json["status"].toString()));
                } catch (const std::exception &e) {
                    error = QString::fromUtf8(e.what());
                }
            }
        }
        routingDir.reset();
        endOperation(error);
    };
    connect(process, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            done(-1);
    });
    connect(
        process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
        [done](int code, QProcess::ExitStatus status) { done(status == QProcess::NormalExit ? code : -1); });
    launch();
}

namespace
{
// Use a virtualized table so inspecting many input frames does not allocate
// a widget or table item for every signal in every frame.
class LogicTable final : public QAbstractTableModel
{
public:
    LogicTable(const mol::Design &design, const mol::Simulation &setup)
        : layout(design), config(setup), outputs(mol::evaluate(layout, config.inputs, config.words)),
          ports(outputs.keys())
    {
    }

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : config.words.size();
    }
    int columnCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : config.inputs.size() + outputs.size();
    }
    QVariant headerData(int col, Qt::Orientation orientation, int role) const override
    {
        if (role != Qt::DisplayRole)
            return {};
        if (orientation == Qt::Vertical)
            return col + 1;
        if (col < config.inputs.size())
            return config.inputs[col];
        const auto port = ports.at(col - config.inputs.size());
        return port + QString("  (+%1)").arg(config.latency.value(port));
    }
    QVariant data(const QModelIndex &idx, int role) const override
    {
        if (!idx.isValid())
            return {};
        if (role == Qt::TextAlignmentRole)
            return int(Qt::AlignCenter);
        if (role != Qt::DisplayRole)
            return {};
        const int c = idx.column(), r = idx.row();
        if (c < config.inputs.size())
            return config.words[r][c];
        return outputs.value(ports.at(c - config.inputs.size())).at(r);
    }
    void setVectors(const QStringList &words)
    {
        const auto bits = mol::evaluate(layout, config.inputs, words);
        beginResetModel();
        config.words = words;
        outputs = bits;
        endResetModel();
    }
    const QStringList &words() const { return config.words; }

private:
    mol::Design layout;
    mol::Simulation config;
    QMap<QString, QString> outputs;
    QStringList ports;
};
} // namespace

void MolecularEditor::verifyLogic()
{
    if (!rules.errors.isEmpty())
        return showRules();
    if (state.design.tiles.isEmpty())
        return reportError(tr("Digital verification requires SIM(7) templates."));
    try {
        LogicTable model(state.design, state.sim);
        QDialog dlg(this);
        dlg.setObjectName("molecularLogic");
        dlg.setWindowTitle(tr("Digital Verification · SIM(7)"));
        auto *layout = new QVBoxLayout(&dlg);
        layout->addWidget(hint(tr("Each row follows one input vector through the design. Output headers show "
                                  "the delay in cycles. This check uses gate logic and synchronous timing.")));
        const bool programmable = state.sim.inputs == QStringList{"d0", "d1", "s0", "s1"} &&
                                  rules.outputs == QStringList{"y0", "y1"} && state.design.tiles.size() == 30 &&
                                  state.sim.latency.value("y0") == 8 && state.sim.latency.value("y1") == 8;
        QComboBox *modes = nullptr;
        if (programmable) {
            modes = new QComboBox;
            modes->setObjectName("switchMode");
            modes->addItem(tr("Current input vectors"));
            modes->addItem(tr("00 · Broadcast d0"), "00");
            modes->addItem(tr("01 · Straight through"), "01");
            modes->addItem(tr("10 · Swap"), "10");
            modes->addItem(tr("11 · Broadcast d1"), "11");
            modes->addItem(tr("All 16 input and configuration combinations"), "all");
            auto *form = new QFormLayout;
            form->addRow(tr("Switch configuration"), modes);
            layout->addLayout(form);
            connect(modes, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, [&] {
                const auto mode = modes->currentData().toString();
                QStringList words;
                if (mode.isEmpty())
                    words = state.sim.words;
                else if (mode == "all")
                    for (int i = 0; i < 16; ++i)
                        words << QString::number(i, 2).rightJustified(4, '0');
                else
                    for (const auto *input : {"00", "01", "10", "11"})
                        words << input + mode;
                model.setVectors(words);
            });
        }
        auto *view = new QTableView;
        view->setModel(&model);
        view->setAlternatingRowColors(true);
        view->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        view->horizontalHeader()->setMinimumSectionSize(70);
        layout->addWidget(view);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (modes) {
            buttons->addButton(tr("Use These Vectors"), QDialogButtonBox::AcceptRole);
            connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        }
        layout->addWidget(buttons);
        dlg.resize(UiScale::windowSize(&dlg, {680, 500}));
        if (dlg.exec() == QDialog::Accepted && model.words() != state.sim.words) {
            auto next = state;
            next.sim.words = model.words();
            next.customWords = true;
            commit(next, tr("Switch configuration"));
        }
    } catch (const std::exception &e) {
        reportError(QString::fromUtf8(e.what()));
    }
}
