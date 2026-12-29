// Include the parser before Qt defines its emit macro.
#include <parsing/scalarExpression.h>
#include "SequentialLayout.h"
#include "LayoutPaths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <sstream>

namespace {
QStringList statePairs(const QString &text)
{
    if (text.trimmed().isEmpty()) return {};
    auto pairs = text.split(',');
    for (auto &pair : pairs)
        pair = pair.section(':', 0, 0).trimmed() + ":" + pair.section(':', 1).trimmed();
    return pairs;
}

QStringList intervals(const QString &text)
{
    auto values = text.split(',');
    for (auto &value : values) value = value.trimmed();
    return values;
}

bool save(const QString &path, const QByteArray &contents)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

QString python3()
{
    const auto bundled = qEnvironmentVariable("IFCN_LAYOUT_PYTHON");
    if (!bundled.isEmpty() && QFileInfo(bundled).isExecutable()) return bundled;
    auto python = QStandardPaths::findExecutable("python3");
#ifdef Q_OS_WIN
    if (python.isEmpty()) python = QStandardPaths::findExecutable("python");
#endif
    return python;
}
}

SequentialLayout::SequentialLayout(QObject *parent) : QObject(parent)
{
    process.setProcessChannelMode(QProcess::MergedChannels);
    connect(&process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &SequentialLayout::advance);
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            emit failed(tr("Could not launch %1. %2").arg(process.program(), process.errorString()));
    });
}

SequentialLayout::~SequentialLayout()
{
    if (process.state() == QProcess::NotRunning) return;
    process.disconnect(this);
    process.kill();
    process.waitForFinished();
}

QString SequentialLayout::validate(const LayoutOptions &options)
{
    const auto values = intervals(options.iiCandidates);
    if (values.size() > 16) return tr("Enter at most 16 II candidates.");
    QSet<int> seen;
    for (const auto &value : values) {
        const int ii = value.toInt();
        if (ii <= 0 || ii > 1000000 || ii % 4 != 0)
            return tr("Use positive multiples of 4 up to 1000000, e.g. 4,8,12.");
        if (seen.contains(ii)) return tr("Enter each II candidate only once.");
        seen.insert(ii);
    }

    static const QRegularExpression syntax(R"(^[A-Za-z_][A-Za-z0-9_$]*:[A-Za-z_][A-Za-z0-9_$]*$)");
    QSet<QString> inputs, outputs;
    for (const auto &pair : statePairs(options.statePairs)) {
        if (!syntax.match(pair).hasMatch()) return tr("Enter pairs such as d0:q0, d1:q1 or leave blank.");
        const QString d = pair.section(':', 0, 0), q = pair.section(':', 1);
        if (inputs.contains(q)) return tr("Each Q input must occur only once.");
        inputs.insert(q);
        outputs.insert(d);
    }
    if (inputs.intersects(outputs)) return tr("D outputs and Q inputs must be distinct.");
    if (options.maxSamePhase < 1 || options.maxSamePhase > 4)
        return tr("The same-phase limit must be between 1 and 4.");
    if ((options.method == LayoutMethod::RegisterCut ? options.cutSpacing : options.feedbackSpacing) < 2)
        return tr("Gate spacing must be at least 2 tiles.");
    return {};
}

void SequentialLayout::start(const QString &filePath, const LayoutOptions &options)
{
    settings = options;
    const QString issue = validate(settings);
    if (!issue.isEmpty()) return emit failed(issue);
    const auto source = readFile(filePath);
    if (source.isEmpty()) return emit failed(tr("Cannot read Verilog from %1.").arg(filePath));
    if (!working.isValid() || !save(working.filePath("input.v"), source))
        return emit failed(tr("Cannot prepare a temporary directory for sequential layout."));
    process.setWorkingDirectory(working.path());

    const QFileInfo info(filePath);
    const QString name = info.completeBaseName() + (settings.method == LayoutMethod::RegisterCut
                                                     ? "_register_cut" : "_cyclic_feedback");
    outputBase = layoutOutputBase(info).filePath(name + "/" + name);

    // Never interpolate a user path or option into the synthesis command.
    QString code = QString::fromUtf8(source);
    code.replace(QRegularExpression(R"(//[^\n]*|/\*[\s\S]*?\*/)"), " ");
    auto pairs = statePairs(settings.statePairs);
    if (code.contains(QRegularExpression(R"(\balways(?:_ff|_comb|_latch)?\b)"))) {
        if (!pairs.isEmpty()) return emit failed(tr("Leave state pairs blank for RTL synthesis."));
        const auto yosys = QStandardPaths::findExecutable(qEnvironmentVariable("IFCN_YOSYS", "yosys"));
        if (yosys.isEmpty() || python3().isEmpty())
            return emit failed(tr("RTL requires Yosys and Python 3. "
                                  "Set IFCN_YOSYS to the executable or supply a register-cut netlist."));
        if (!QFile::copy(":/sequential/yosys_json_to_seqir.py", working.filePath("import.py")))
            return emit failed(tr("Cannot prepare the RTL importer."));
        emit progress(tr("Synthesizing synchronous RTL with Yosys…"));
        return launch(Stage::Synthesis, yosys, {"-q", "-p",
            "read_verilog -sv input.v; hierarchy -check -auto-top; proc; flatten; opt; dffunmap; "
            "techmap; abc -g AND,OR; clean; write_json yosys.json"});
    }

    try {
        std::istringstream stream(source.toStdString());
        const auto module = ifcn::verilog::readScalarModule(stream);
        if (pairs.isEmpty()) {
            static const QRegularExpression dataPort(R"(^[dD][0-9]*$)");
            for (const auto &output : module.outputs) {
                const auto d = QString::fromStdString(output);
                if (!dataPort.match(d).hasMatch()) continue;
                const auto q = (d.startsWith('D') ? "Q" : "q") + d.mid(1);
                if (module.inputs.count(q.toStdString())) pairs << d + ":" + q;
            }
        }
        if (pairs.isEmpty())
            return emit failed(tr("No D:Q ports found. Enter state pairs such as next:current."));
        for (const auto &pair : pairs) {
            if (!module.outputs.count(pair.section(':', 0, 0).toStdString()) ||
                !module.inputs.count(pair.section(':', 1).toStdString()))
                return emit failed(tr("Invalid pair %1. D must be an output and Q an input.").arg(pair));
        }
    } catch (const std::exception &error) {
        return emit failed(tr("Cannot read the register-cut netlist. %1").arg(QString::fromUtf8(error.what())));
    }
    route("input.v", pairs);
}

void SequentialLayout::launch(Stage next, const QString &program, const QStringList &args)
{
    stage = next;
    process.start(program, args);
}

void SequentialLayout::advance(int code, QProcess::ExitStatus status)
{
    const auto log = QString::fromLocal8Bit(process.readAll()).trimmed();
    if (status != QProcess::NormalExit || code != 0) {
        const auto detail = log.isEmpty() ? tr("Exit code %1").arg(code) : log.right(1200);
        return emit failed(tr("%1 failed. %2").arg(QFileInfo(process.program()).fileName(), detail));
    }
    switch (stage) {
    case Stage::Synthesis:
        emit progress(tr("Extracting register boundaries…"));
        return launch(Stage::Import, python3(), {"-B", "import.py", "yosys.json", "-o", "seqir.json",
                      "--legacy-cut-verilog", "cut.v", "--state-manifest", "state.json", "--compact-legacy-names"});
    case Stage::Import: {
        const auto manifest = QJsonDocument::fromJson(readFile(working.filePath("state.json"))).object();
        const auto states = manifest["ifcn_sequential_pnr"].toObject()["state_arguments"].toArray();
        QStringList pairs;
        for (const auto &state : states) pairs << state.toString();
        if (pairs.isEmpty()) return emit failed(tr("No supported synchronous registers found."));
        // The cut netlist omits clocks. Both solvers assign a single II to all boundaries.
        const auto clocks = manifest["cut_dag"].toObject()["clock_signals_excluded"].toArray();
        if (clocks.size() != 1)
            return emit failed(tr("Sequential layout requires a single clock domain. Found %1.").arg(clocks.size()));
        return route("cut.v", pairs);
    }
    case Stage::Routing:
        return publish();
    }
}

void SequentialLayout::route(const QString &input, const QStringList &boundaries)
{
    const bool cyclic = settings.method == LayoutMethod::CyclicFeedback;
    const QString name = cyclic ? "ifcn_paper_cyclic_pnr" : "ifcn_sequential_pnr";
    QStringList dirs{QCoreApplication::applicationDirPath()};
#ifdef Q_OS_MACOS
    // CMake builds the two helpers alongside the uninstalled .app bundle.
    dirs << QDir(dirs.first()).absoluteFilePath("../../..");
#endif
    const auto solver = QStandardPaths::findExecutable(name, dirs);
    if (solver.isEmpty()) return emit failed(tr("Missing %1 beside the iFCN executable.").arg(name));

    emit cutNetlistReady(working.filePath(input));
    QStringList args{input, "layout.ifcn"};
    for (const QString &pair : boundaries) args << "--state" << pair;
    args << "--ii" << intervals(settings.iiCandidates).join(',')
         << "--max-same-phase" << QString::number(settings.maxSamePhase)
         << "--spacing" << QString::number(cyclic ? settings.feedbackSpacing : settings.cutSpacing);
    if (cyclic) {
        args << "--clocking" << (settings.useFixedClock ? "use" : "free");
        if (settings.feedbackPlacementSeeds) args << "--feedback-placement-seeds";
        if (settings.alignStateOutputs) args << "--align-state-outputs";
    }
    emit progress(tr("Routing and solving phase constraints for %1 state boundaries…").arg(boundaries.size()));
    launch(Stage::Routing, solver, args);
}

void SequentialLayout::publish()
{
    const auto layout = readFile(working.filePath("layout.ifcn"));
    auto json = readFile(working.filePath("layout.ifcn.json"));
    auto report = QJsonDocument::fromJson(json).object();
    if (layout.isEmpty() || report["mapping_mode"].toString() != "sequential" ||
        !report["tile_phase_drc"].toBool() || report["initiation_interval"].toInt() <= 0)
        return emit failed(tr("The solver did not return a validated sequential layout."));

    // The solver sees compact D:Q names only. Retain the RTL bit mapping and
    // initial state in the saved report before the job directory is removed.
    const auto statePath = working.filePath("state.json");
    if (QFileInfo::exists(statePath)) {
        report["state_manifest"] = QJsonDocument::fromJson(readFile(statePath)).object();
        json = QJsonDocument(report).toJson();
    }

    const auto path = outputBase + ".ifcn";
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !save(path + ".json", json) || !save(path, layout))
        return emit failed(tr("Cannot save the sequential layout and report in %1.").arg(QFileInfo(path).absolutePath()));
    emit finished(path);
}
