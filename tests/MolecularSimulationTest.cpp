#include "molecular/MolecularSimulation.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace
{
using namespace mol;

void require(bool ok, const QString &message)
{
    if (!ok)
        throw std::runtime_error(message.toStdString());
}

void rejected(const Design &design, const Simulation &config, const QString &reason, Progress progress = {})
{
    try {
        simulate(design, config, progress);
    } catch (const std::runtime_error &e) {
        require(QString::fromUtf8(e.what()).contains(reason, Qt::CaseInsensitive),
                "Expected " + reason + ", got " + e.what());
        return;
    }
    require(false, "Expected rejection: " + reason);
}

Simulation vectors(const Design &design, const QString &path)
{
    const auto report = check(design);
    require(report.errors.isEmpty(), report.errors.join("\n"));
    Simulation config;
    config.database = path;
    config.inputs = report.inputs;
    require(config.inputs.size() <= 3, "Unexpected template input count.");
    for (int i = 0; i < (1 << config.inputs.size()); ++i)
        config.words << QString::number(i, 2).rightJustified(config.inputs.size(), '0');
    return config;
}

void validation()
{
    auto d = assemble({{{0, 0}, "0_AND_dw"}});
    const auto good = vectors(d, {});
    auto config = good;
    rejected(d, config, "SCERPA");
    rejected(d, config, "cancelled", [](int done, int total) { return done != 0 || total != 140; });
    config.holdStep = 0;
    rejected(d, config, "hold");
    config.holdStep = 29;
    rejected(d, config, "hold");
    config = good;
    config.inputs[1] = config.inputs[0];
    rejected(d, config, "names");
    config = good;
    config.words[0] = "0X";
    rejected(d, config, "binary");
    config.words.clear();
    rejected(d, config, "vector");
    config = good;
    config.load = -1;
    rejected(d, config, "load");
    config.load = std::numeric_limits<int>::max();
    rejected(d, config, "MiB");
    config = good;
    config.latency["Y"] = 0;
    rejected(d, config, "latency");

    QTemporaryDir temp;
    require(temp.isValid(), "Temporary directory unavailable.");
    config = good;
    config.database = temp.path();
    rejected(d, config, "Cannot read");
    QFile info(temp.filePath("info.txt"));
    require(info.open(QIODevice::WriteOnly) && info.write("not DB17") > 0, "Cannot prepare bad database.");
    info.close();
    rejected(d, config, "SHA-256");

    d.tiles.clear();
    rejected(d, good, "latency");
    config.latency["Y"] = std::numeric_limits<int>::max();
    rejected(d, config, "steps");
    config.latency["Y"] = 2000000;
    rejected(d, config, "MiB");
    config.latency["Y"] = 1;
    d.sites.append({QPoint(12, 4), Role::Active, 0, {}, 0});
    rejected(d, config, "overlaps");
}

// The reference is molfcn_studio.db17.simulate's full four-charge NumPy
// solve. Hash "upper lower\n" in rounded nanovolts to cover both lanes at
// all 140 steps without bundling an external database or trace files.
void compareAnd(const Result &result)
{
    const Trace &trace = result.outputs.first();
    require(result.molecules == 92 && trace.first.size() == 140, "Wrong loaded AND geometry or drain.");
    QByteArray samples;
    for (int i = 0; i < 140; ++i)
        samples += QByteArray::number(qRound64(trace.first[i] * 1e9)) + " " +
                   QByteArray::number(qRound64(trace.second[i] * 1e9)) + "\n";
    const auto fingerprint = QCryptographicHash::hash(samples, QCryptographicHash::Sha256).toHex();
    require(fingerprint == "9b83c239800400610d30fe10f782626da8bbddf85efa9a8a8eeed145fc86ece5",
            "AND 140-step DB17 trace differs: " + QString::fromLatin1(fingerprint));
    constexpr double hold[][2] = {{-0.4610826951762997, -0.4599575485264181},
                                  {-0.4610228533186745, -0.4597470291829685},
                                  {-0.4610802232133565, -0.4599524153466570},
                                  {0.4601570030493721, 0.4611288166244009}};
    for (int i = 0; i < 4; ++i) {
        const int t = 35 + i * 28;
        require(std::abs(trace.first[t] - hold[i][0]) < 1e-11 && std::abs(trace.second[t] - hold[i][1]) < 1e-11,
                QString("AND voltage mismatch at step %1.").arg(t + 1));
    }
}

void templates(const QString &path)
{
    const QMap<QString, QString> truth = {{"AND", "0001"}, {"OR", "0111"}, {"MAJ", "00010111"},
                                          {"INV", "10"},   {"WIRE", "01"}, {"FANOUT", "01"}};
    require(library().size() == 56, "Missing SIM(7) templates.");
    int tested = 0;
    for (const auto &tile : library()) {
        const Design d = assemble({{{0, 0}, tile.id}});
        const auto config = vectors(d, path);
        int last = -1;
        const int steps = (config.words.size() + 1) * 28;
        const auto result = simulate(d, config, [&](int done, int total) {
            require(total == steps && done >= last && done <= last + 1 && done <= total,
                    "Nonmonotone or incomplete progress for " + tile.id);
            last = done;
            return true;
        });
        require(last == steps && result.maxResidual > 0. && result.maxResidual < 5e-6,
                "Convergence: " + tile.id);
        require(result.outputs.size() == tile.outputs.size(), "Missing output: " + tile.id);
        for (const auto &trace : result.outputs) {
            require(trace.first.size() == steps && trace.second.size() == steps, "Waveform length: " + tile.id);
            require(trace.bits == truth.value(tile.kind), tile.id + " returned " + trace.bits);
            for (int i = 0; i < trace.bits.size(); ++i) {
                const int t = (i + 1) * 28 + 7;
                const double sign = trace.bits[i] == '1' ? 1. : -1.;
                require(sign * trace.first[t] > 0.44 && sign * trace.second[t] > 0.44,
                        "Weak or inconsistent loaded readout: " + tile.id);
            }
        }
        if (tile.id == "0_AND_dw")
            compareAnd(result);
        tested += config.words.size();
    }
    require(tested == 184, "Unexpected number of SIM(7) truth-table entries.");
    qInfo() << "Passed 56 SIM(7) templates, 184 vectors, and 140 two-lane AND steps.";
}

void slowMux(const QString &path)
{
    // This routed mux still has a 5.54 uV residual at iteration 4000
    // of step 5. Keep the original tolerance and a single input frame.
    const auto design = assemble({{{0, 0}, "1_Lwire_dxdw"},
                                  {{10, 0}, "0_AND_up"},
                                  {{10, 10}, "1_T_dxdw"},
                                  {{20, 0}, "bus_horizontal_dx"},
                                  {{20, 10}, "inv_horizontal_dx"},
                                  {{30, 0}, "0_OR_up"},
                                  {{30, 10}, "1_AND_dw"},
                                  {{30, 20}, "bus_vertical_up"},
                                  {{30, 30}, "bus_vertical_up"}});
    auto config = vectors(design, path);
    config.words = QStringList{"000"};
    const auto result = simulate(design, config);
    const auto trace = result.outputs.value("Y");
    require(result.maxResidual > 0. && result.maxResidual < 5e-6 &&
                trace.first.size() == 140 && trace.second.size() == 140 && trace.bits == "0",
            "Slow DB17 mux did not converge to the expected output.");
}

void extraCases(const QString &path)
{
    auto d = assemble({{{0, 0}, "0_AND_dw"}});
    auto config = vectors(d, path);
    rejected(d, config, "cancelled", [](int done, int) { return done < 3; });

    // A raw layout requires explicit latency. Sampling early during startup
    // exposes opposite signs on the two lanes, hence X.
    d.tiles.clear();
    config.words = QStringList{"00"};
    config.latency["Y"] = 0;
    config.holdStep = 2;
    auto result = simulate(d, config);
    require(result.outputs["Y"].bits == "X", "Conflicting lanes must read X.");
    config.load = 0;
    require(simulate(d, config).molecules == 76, "Unloaded probe has wrong molecule count.");

    d = assemble({{{0, 0}, "0_AND_dw"}, {{10, 0}, "inv_horizontal_dx"}});
    result = simulate(d, vectors(d, path));
    require(result.molecules == 160 && result.outputs["Y"].bits == "1110" &&
                result.outputs["Y"].first.size() == 168,
            "AND to INV cascade mismatch.");

    // The near wire and the two-tile path terminate in different cycles.
    d = assemble(
        {{{0, 0}, "bus_horizontal_dx"}, {{0, 40}, "bus_horizontal_dx"}, {{10, 40}, "bus_horizontal_dx"}});
    config = vectors(d, path);
    std::reverse(config.inputs.begin(), config.inputs.end());
    result = simulate(d, config);
    require(result.outputs["Y"].bits == "0101" && result.outputs["Y2"].bits == "0011" &&
                result.outputs["Y"].first.size() == 168,
            "Input order or per-output drain mismatch.");

    // Explicit DB17 directory and Windows line endings are both accepted.
    QDir dir(path);
    if (dir.exists("Database/17.ideal_zwitterionic"))
        dir.cd("Database/17.ideal_zwitterionic");
    QTemporaryDir temp;
    require(temp.isValid(), "Temporary directory unavailable.");
    for (const auto name : {"info.txt", "ck1.txt", "ck3.txt"}) {
        QFile src(dir.filePath(name)), dst(temp.filePath(name));
        require(src.open(QIODevice::ReadOnly) && dst.open(QIODevice::WriteOnly),
                "Cannot prepare CRLF fixture.");
        const auto bytes = src.readAll().replace("\r\n", "\n").replace("\n", "\r\n");
        require(dst.write(bytes) == bytes.size(), "Cannot write CRLF fixture.");
    }
    d = assemble({{{0, 0}, "0_AND_dw"}});
    config = vectors(d, temp.path());
    compareAnd(simulate(d, config));
    for (const auto name : {"ck3.txt", "ck1.txt"}) {
        QFile file(temp.filePath(name));
        require(file.open(QIODevice::Append) && file.write("x") == 1,
                "Cannot corrupt temporary transfer table.");
        file.close();
        rejected(d, config, name);
    }
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        validation();
        QString path = app.arguments().value(1, qEnvironmentVariable("IFCN_SCERPA_ROOT"));
        if (path.isEmpty()) {
            path = QFileInfo(QString::fromUtf8(__FILE__)).dir().absoluteFilePath("../../molfcn/SCERPA");
            if (!QDir(path).exists("Database/17.ideal_zwitterionic")) {
                qInfo() << "Validation passed. DB17 numerical cases skipped. Set IFCN_SCERPA_ROOT to run them.";
                return 0;
            }
        }
        templates(path);
        slowMux(path);
        extraCases(path);
        qInfo() << "Passed DB17 cancellation, probe, cascade, input-order, delay and file checks.";
        return 0;
    } catch (const std::exception &e) {
        qCritical().noquote() << e.what();
        return 1;
    }
}
