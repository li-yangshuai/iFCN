#include "Array32Compiler.h"
#include "Array32.h"
#include "Array32Logic.h"
#include "Array32Replay.h"
#include "Array32Verilog.h"

#include <QCoreApplication>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <random>
#include <stdexcept>

static void initFabric()
{
    Q_INIT_RESOURCE(fpga_fabric);
}

namespace mol::fpga
{
namespace
{
void check(const std::atomic_bool *cancel)
{
    if (cancel && cancel->load())
        throw std::runtime_error("FPGA compilation canceled.");
}

void writeFile(const QString &name, const QByteArray &data)
{
    QFile file(name);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.flush())
        throw std::runtime_error(file.errorString().toStdString());
}

// A packaged build runs the same bundled solver as the SIM(7) editor.
// Source builds use the library embedded by rcc, never a sibling checkout.
QJsonObject invoke(const QJsonObject &request, const std::atomic_bool *cancel, const QByteArray &source = {})
{
    check(cancel);
    QTemporaryDir job;
    if (!job.isValid())
        throw std::runtime_error(job.errorString().toStdString());
    writeFile(job.filePath("request.json"), QJsonDocument(request).toJson(QJsonDocument::Compact));
    if (!source.isEmpty())
        writeFile(job.filePath(request["system_verilog"].toBool() ? "circuit.sv" : "circuit.v"), source);
    QProcess process;
    process.setWorkingDirectory(job.path());
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("IFCN_CHATFCN_API_KEY");
    env.remove("OPENAI_API_KEY");
    env.insert("IFCN_ROUTER_WATCH_STDIN", "1");
    env.insert("OPENBLAS_NUM_THREADS", "1");
    process.setProcessEnvironment(env);
    QString program = QDir(QCoreApplication::applicationDirPath()).filePath("ifcn_molecular_pnr");
#ifdef Q_OS_WIN
    program += ".exe";
#endif
    QStringList args{"--fpga"};
    if (!QFileInfo(program).isFile()) {
        static const bool initialized = (initFabric(), true);
        Q_UNUSED(initialized);
        const QString root = ":/molecular/fpga_fabric";
        QDirIterator files(root, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const auto file = files.next();
            const auto relative = file.mid(root.size() + 1);
            if (relative.startsWith("experiments/") &&
                !relative.endsWith("/" + request["name"].toString() + ".json.gz"))
                continue;
            const auto target = job.filePath("fpga_fabric/" + relative);
            if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(file, target))
                throw std::runtime_error("Cannot stage the MolFCN algorithm library.");
        }
        program.clear();
        for (const auto &name : {qEnvironmentVariable("IFCN_MOLECULAR_PYTHON"), QStringLiteral("python3"),
                                 QStringLiteral("python")}) {
            if (name.isEmpty())
                continue;
            const auto candidate = QStandardPaths::findExecutable(name);
            if (!candidate.isEmpty() && !candidate.contains("/Microsoft/WindowsApps/", Qt::CaseInsensitive)) {
                program = candidate;
                break;
            }
        }
        if (program.isEmpty())
            throw std::runtime_error("Install Python 3.10+ or use the full iFCN package.");
        args = QStringList{"-E", "-s", "-B", "-m", "fpga_fabric.adapter"};
    }
    process.start(program, args);
    if (!process.waitForStarted(5000))
        throw std::runtime_error(process.errorString().toStdString());
    QElapsedTimer elapsed;
    elapsed.start();
    while (!process.waitForFinished(50) && process.state() != QProcess::NotRunning) {
        if ((cancel && cancel->load()) || elapsed.elapsed() > 120000) {
            process.closeWriteChannel();
            if (!process.waitForFinished(1500)) {
                process.kill();
                process.waitForFinished();
            }
            check(cancel);
            throw std::runtime_error("The MolFCN solver exceeded the time limit.");
        }
    }
    check(cancel);
    auto data = process.readAllStandardOutput().trimmed();
    const auto result = QJsonDocument::fromJson(data.mid(data.lastIndexOf('\n') + 1)).object();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 || result.isEmpty()) {
        auto error = process.readAllStandardError().trimmed();
        throw std::runtime_error(error.isEmpty()
                                     ? "The MolFCN solver returned no result."
                                     : error.mid(error.lastIndexOf('\n') + 1).left(512).toStdString());
    }
    if (result.contains("error"))
        throw std::runtime_error(result["error"].toString().toStdString());
    return result;
}

quint32 maskFor(int pins)
{
    return pins == 32 ? ~quint32(0) : (1u << pins) - 1;
}

QStringList strings(const QJsonValue &array)
{
    QStringList values;
    for (const auto &value : array.toArray())
        values.append(value.toString());
    return values;
}

QJsonObject netlistRequest(const ArrayNetlist &rtl)
{
    QJsonArray gates, sinks;
    for (const auto &gate : rtl.gates)
        gates.append(QJsonArray{gate.a, gate.b, gate.truth});
    for (int net : rtl.sinks)
        sinks.append(net);
    return {{"inputs", QJsonArray::fromStringList(rtl.inputs)},
            {"outputs", QJsonArray::fromStringList(rtl.outputs)},
            {"sinks", sinks},
            {"gates", gates}};
}
} // namespace

QJsonObject planArrayPasses(const QByteArray &verilog, int lanes, bool yosys, const std::atomic_bool *cancel,
                            bool systemVerilog)
{
    check(cancel);
    if (verilog.size() > 1024 * 1024)
        throw std::runtime_error("The Verilog source exceeds 1 MiB.");
    QJsonObject request = yosys ? QJsonObject{} : netlistRequest(synthesizeArray32(verilog));
    request.insert("action", "plan");
    request.insert("lanes", lanes);
    request.insert("system_verilog", systemVerilog);
    request.insert("yosys", yosys);
    return invoke(request, cancel, yosys ? verilog : QByteArray());
}

QJsonObject remapArrayExperiment(const QString &name, const std::atomic_bool *cancel)
{
    return invoke({{"action", "remap"}, {"name", name}}, cancel);
}

QJsonObject runArrayExperiment(const QString &name, int batch, const std::atomic_bool *cancel)
{
    return invoke({{"action", "experiment"}, {"name", name}, {"batch", batch}}, cancel);
}

ArrayCompilation compileArray32(const QByteArray &verilog, const std::atomic_bool *cancel,
                                std::function<void(int)> progress, MappingMode mode, bool yosys, bool systemVerilog)
{
    auto report = [&](int value) {
        check(cancel);
        if (progress)
            progress(value);
    };
    report(0);
    if (verilog.size() > 1024 * 1024)
        throw std::runtime_error("The Verilog source exceeds 1 MiB.");
    const auto rtl = synthesizeArray32(verilog);
    report(10);
    const auto policy = mode == MappingMode::FixedOrder    ? "fixed_order"
                        : mode == MappingMode::LegalSearch ? "legal_search"
                                                           : "optimized";
    auto request = netlistRequest(rtl);
    request.insert("action", "compile");
    request.insert("mode", policy);
    request.insert("system_verilog", systemVerilog);
    request.insert("yosys", yosys);
    request.insert("controls", QJsonArray::fromStringList(array32().controls));
    const auto mapped = invoke(request, cancel, yosys ? verilog : QByteArray());
    ArrayCompilation result;
    result.mode = mode;
    result.yosys = yosys;
    result.bits = mapped["bits"].toString().toLatin1();
    result.inputs = strings(mapped["inputs"]);
    result.outputs = strings(mapped["outputs"]);
    result.luts = mapped["luts"].toInt(-1);
    result.constants = mapped["constants"].toInt(-1);
    result.relays = mapped["relays"].toInt(-1);
    result.switches = mapped["switches"].toInt(-1);
    result.crossings = mapped["crossings"].toInt(-1);
    result.simultaneous = mapped["simultaneous"].toInt(-1);
    if (result.luts < 0 || result.relays < 0 || result.constants < 0 ||
        result.luts + result.relays + result.constants > 32 || result.switches < 0 || result.switches > 400 ||
        result.simultaneous < 0 || result.crossings < result.simultaneous || result.crossings > 1232 ||
        result.inputs.size() != rtl.inputs.size() || result.outputs != rtl.outputs ||
        result.bits.size() != 304 || QByteArray::fromHex(result.bits).toHex() != result.bits)
        throw std::runtime_error("Invalid MolFCN configuration or port map.");
    QVector<int> order;
    for (const auto &name : rtl.inputs) {
        const int pin = result.inputs.indexOf(name);
        if (pin < 0)
            throw std::runtime_error("Missing FPGA input pin.");
        order.append(pin);
    }
    if (array32DelayMismatches(result.bits))
        throw std::runtime_error("FPGA input delays are not aligned.");
    report(40);

    const int count = rtl.inputs.size();
    const quint32 outputs = maskFor(rtl.outputs.size());
    result.exhaustive = count <= 16;
    result.vectors = result.exhaustive ? 1 << count : 4096;
    QVector<quint32> words(result.vectors), expected(result.vectors);
    std::mt19937 random(0x32ace);
    for (int i = 0; i < result.vectors; ++i) {
        if (i % 256 == 0)
            report(40 + i * 30 / result.vectors);
        quint32 input = i;
        if (!result.exhaustive) {
            const quint32 mask = maskFor(count);
            if (i < 2)
                input = i ? mask : 0;
            else if (i < 2 + count * 2)
                input = (1u << ((i - 2) / 2)) ^ (i & 1 ? mask : 0);
            else
                input = random() & mask;
        }
        quint32 word = 0;
        for (int pin = 0; pin < count; ++pin)
            if (input & (1u << pin))
                word |= 1u << order[pin];
        words[i] = word;
        expected[i] = rtl.reference(input);
        if ((evaluateArray32(result.bits, word) & outputs) != expected[i])
            throw std::runtime_error("FPGA static output disagrees with the Verilog source.");
    }
    report(70);
    const auto stream = replayArray32(result.bits, words, cancel);
    if (stream.size() != words.size())
        throw std::runtime_error("Incomplete FPGA frame replay.");
    for (int i = 0; i < stream.size(); ++i)
        if ((stream[i] & outputs) != expected[i])
            throw std::runtime_error(QString("FPGA output disagrees with Verilog at cycle %1.")
                                         .arg(array32().latency + i)
                                         .toStdString());
    report(100);
    return result;
}
} // namespace mol::fpga
