#include "ComparisonJob.h"
#include "Db17Model.h"
#include "ui/UiScale.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <stdexcept>

namespace db17
{
namespace
{
void saveFile(const QString &name, const QByteArray &body)
{
    QSaveFile file(name);
    if (!file.open(QIODevice::WriteOnly) || file.write(body) != body.size() || !file.commit())
        throw std::runtime_error(file.errorString().toStdString());
}

QByteArray snapshot(const mol::Design &design, const mol::Simulation &sim, const QByteArray &qll)
{
    const auto check = mol::check(design);
    if (!check.errors.isEmpty())
        throw std::runtime_error(check.errors.join("\n").toStdString());
    if (check.outputs.isEmpty() || sim.words.isEmpty() || sim.latency.size() != check.outputs.size())
        throw std::runtime_error("Set the input vectors and output delays in Molecular Simulation first.");
    QJsonObject delays;
    for (auto i = sim.latency.cbegin(); i != sim.latency.cend(); ++i)
        delays[i.key()] = i.value();
    const QString db = Job::database();
    QJsonObject project{{"version", 1}, {"model", "DB17"}, {"qll", QString::fromUtf8(qll)},
                        {"geometryMode", design.tiles.isEmpty() ? "raw" : "sim7"},
                        {"inputs", QJsonArray::fromStringList(sim.inputs)},
                        {"vectors", QJsonArray::fromStringList(sim.words)}, {"latency", delays},
                        {"load", sim.load}, {"holdStep", sim.holdStep}, {"customVectors", true}};
    if (!db.isEmpty())
        project["database"] = db;
    if (!design.tiles.isEmpty()) {
        const auto logic = mol::evaluate(design, sim.inputs, sim.words);
        QJsonArray expected;
        for (int j = 0; j < sim.words.size(); ++j) {
            QString word;
            for (const auto &port : logic.keys())
                word += logic[port].at(j);
            expected.append(word);
        }
        project["expected"] = expected;
    }
    return QJsonDocument(project).toJson();
}
} // namespace

QDir Job::backendRoot()
{
    const QDir bin(QCoreApplication::applicationDirPath());
    if (bin == QDir(QStringLiteral(IFCN_PROJECT_BINARY_DIR)))
        return QDir(bin.filePath("src/molecular/pulse"));
#ifdef Q_OS_MAC
    return QDir(bin.filePath("../Resources/src/molecular/pulse"));
#else
    return QDir(bin.filePath("../src/molecular/pulse"));
#endif
}

QString Job::modelRoot(const QString &selection)
{
    const auto path = QDir::fromNativeSeparators(selection.trimmed());
    if (path.isEmpty()) return {};
    QDir dir(QDir::cleanPath(path));
    // Share one root with the native solver, PULSE and live SCERPA.
    if (dir.dirName() == "17.ideal_zwitterionic" && QFileInfo(dir.absolutePath()).dir().dirName() == "Database")
        dir.cdUp();
    if (dir.dirName() == "Database" && dir.exists("17.ideal_zwitterionic"))
        dir.cdUp();
    return dir.absolutePath();
}

QString Job::database()
{
    const auto path = UiScale::settings().value("molecular/scerpa").toString().trimmed();
    if (!path.isEmpty()) return modelRoot(path);
    const auto env = qEnvironmentVariable("IFCN_SCERPA_ROOT").trimmed();
    if (!env.isEmpty()) return modelRoot(env);
    const auto cache = cacheRoot();
    if (!cache.isEmpty() && QDir(cache).exists()) return cache;
    // Development builds can reuse verified local tables when no model was configured.
    if (QDir(QCoreApplication::applicationDirPath()) == QDir(QStringLiteral(IFCN_PROJECT_BINARY_DIR))) {
        const QDir local(QStringLiteral(IFCN_PROJECT_SOURCE_DIR "/../molfcn/SCERPA"));
        if (mol::validDb17(local.absolutePath())) return local.canonicalPath();
    }
    return {};
}

QString Job::python()
{
    const auto overridePath = qEnvironmentVariable("IFCN_MOLECULAR_PYTHON");
    if (!overridePath.isEmpty()) return overridePath;
    const auto configured = UiScale::settings().value("molecular/python").toString().trimmed();
    // Older releases persisted interpreter paths. Ignore a removed virtual
    // environment so it cannot hide the installed runtime after an upgrade.
    if (!configured.isEmpty()) {
        const auto executable = QStandardPaths::findExecutable(configured);
        if (!executable.isEmpty()) return executable;
    }
#ifdef Q_OS_WIN
    const auto bundled = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../runtime/python/bin/python.exe");
    if (QFileInfo(bundled).isFile()) return bundled;
#endif
    auto path = QStandardPaths::findExecutable("python3");
    if (path.isEmpty()) path = QStandardPaths::findExecutable("python");
    return path;
}

QString Job::geometryPath(const QString &name)
{
    if (!QStringList{"wire","inv","and2","nand2","c17","fa","adder2","adder4","adder8"}.contains(name))
        return {};
    return backendRoot().filePath("layouts/" + name + ".qll");
}

Job::Job(QObject *parent) : QObject(parent)
{
    process.setProcessChannelMode(QProcess::MergedChannels);
    connect(&process, &QProcess::readyReadStandardOutput, this, &Job::readOutput);
    connect(&process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, &Job::complete);
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            failed(UiScale::bilingual("Cannot start PULSE with %1. Check IFCN_MOLECULAR_PYTHON.",
                                      "无法使用 %1 启动 PULSE，请检查 IFCN_MOLECULAR_PYTHON。")
                       .arg(process.program()) + "\n" + process.errorString());
    });
}

Job::~Job()
{
    process.disconnect(this);
    cancel();
    if (running() && !process.waitForFinished(2000)) {
        process.kill();
        process.waitForFinished(1000);
    }
}

void Job::cancel()
{
    cancelled = true;
    if (!running()) return;
    process.terminate();
    const auto pid = process.processId();
    QTimer::singleShot(2000,this,[this,pid]{
        if (cancelled && running() && process.processId() == pid) process.kill();
    });
}

void Job::start(const QString &name, const mol::Design &design, const mol::Simulation &sim,
                bool cached, bool adaptiveOnly, Reference reference, const QString &device) try
{
    if (running()) return;
    cancelled = false;
    referenceMode = reference;
    const bool circuit = reference == Reference::CircuitRun;
    const bool direct = reference == Reference::ScerpaRecord || reference == Reference::ScerpaRun;
    if (!QStringList{"auto", "cpu", "gpu"}.contains(device) || (cached && adaptiveOnly))
        return failed("Invalid PULSE options.");
    if (circuit && (cached || adaptiveOnly || !QStringList{"c17","fa","adder2","adder4","adder8"}.contains(name)))
        return failed("Select C17 or an adder for circuit timing.");
    if (direct && (cached || adaptiveOnly || !QStringList{"wire","inv","and2","nand2"}.contains(name)))
        return failed("SCERPA comparison requires a supported gate preset.");
    log.clear();
    const bool current = name == "current";
    const auto script = backendRoot().filePath(circuit ? "large_report.py" : current ? "project.py" : "solve.py");
    if (!QFileInfo(script).isFile())
        return failed("Missing PULSE backend: " + script);
    const auto interpreter = python();
    if (interpreter.isEmpty()) return failed("Set IFCN_MOLECULAR_PYTHON to a Python 3 interpreter with NumPy.");
    const auto db = database();
    if (db.isEmpty() || !QDir(db).exists())
        return failed(UiScale::bilingual("Choose a SCERPA folder under File → Molecular Models.",
                                        "请在「文件 → 分子模型」中选择 SCERPA 目录。"));
    const auto dir = qEnvironmentVariable("IFCN_FFT_RESULTS",
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/runs/fft");
    folder = QDir(circuit ? dir + "/circuit-runs" : direct ? dir + "/scerpa" : dir).absoluteFilePath(name + "_" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd_HHmmss") +
                                        "_" + QUuid::createUuid().toString(QUuid::Id128).left(8));
    if (!QDir().mkpath(folder)) return failed("Cannot create " + folder);
    QString input = name;
    if (current) {
        if (design.sites.isEmpty()) return failed("Load a SIM(7) design or select a benchmark.");
        input = folder + "/input.molfcn";
        xml = mol::writeQll(design);
        saveFile(input, snapshot(design, sim, xml));
    } else {
        QFile source(geometryPath(name));
        if (!source.open(QIODevice::ReadOnly)) return failed(source.errorString());
        xml = source.readAll();
    }
    saveFile(folder + "/layout.qll", xml);
    QStringList args{"-B", "-u", script, input, folder, "--device", device};
    if (direct) args << "--vs-scerpa";
    if (reference == Reference::ScerpaRun) args << "--run-scerpa";
    if (!current && cached) args << "--archived-full";
    if (adaptiveOnly) args << "--adaptive-only";
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("IFCN_CHATFCN_API_KEY");
    env.remove("OPENAI_API_KEY");
#ifdef Q_OS_WIN
    const auto bundled = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../runtime/python/bin/python.exe");
    if (QFileInfo(interpreter) != QFileInfo(bundled)) {
        env.remove("PYTHONHOME");
        env.remove("PYTHONPATH");
    }
#endif
    env.insert("IFCN_SCERPA_ROOT", db);
    env.insert("IFCN_PULSE_DLL_DIR", QCoreApplication::applicationDirPath());
    env.insert("PYTHONUTF8", "1");
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(backendRoot().absolutePath());
    process.start(interpreter, args);
} catch (const std::exception &e) {
    failed(QString::fromUtf8(e.what()));
}

void Job::readOutput()
{
    // A fallback notification can span reads or arrive with the next progress line.
    while (process.canReadLine()) {
        const auto bytes = process.readLine();
        log += bytes;
        if (progress) progress(QString::fromUtf8(bytes).trimmed());
    }
}

void Job::complete(int code, QProcess::ExitStatus status) try
{
    readOutput();
    log += process.readAllStandardOutput(); // Include any unterminated diagnostic.
    saveFile(folder + "/run.log", log);
    if (cancelled) return failed(tr("Canceled"));
    if (code || status != QProcess::NormalExit)
        return failed(QString::fromUtf8(log).trimmed().section('\n',-1) + "\n" + folder + "/run.log");
    QFile file(folder + "/result.json");
    if (!file.open(QIODevice::ReadOnly)) return failed(file.errorString());
    auto data = QJsonDocument::fromJson(file.readAll()).object();
    if (referenceMode == Reference::CircuitRun &&
        (data["reference"].toString() != "runtime" || data["runtime"].toArray().size() != 1 ||
         data["methods"].toArray().size() != 1 ||
         data["methods"].toArray().first().toObject()["id"].toString() != "adaptive" ||
         data["methods"].toArray().first().toObject()["archived"].toBool(true)))
        return failed("Invalid circuit timing report.");
    if ((referenceMode == Reference::ScerpaRecord || referenceMode == Reference::ScerpaRun) &&
        (data["reference"].toString() != "scerpa" ||
         data["methods"].toArray().at(0).toObject()["archived"].toBool() !=
          (referenceMode == Reference::ScerpaRecord)))
        return failed("Wrong SCERPA reference source.");
    const auto hash = QCryptographicHash::hash(xml, QCryptographicHash::Sha256).toHex();
    if (data["qll_sha256"].toString().toLatin1() != hash || data["methods"].toArray().isEmpty())
        return failed("Missing solver results or QLL hash mismatch.");
    data["layout_xml"] = QString::fromUtf8(xml);
    data["completed_utc"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    saveFile(folder + "/comparison.json", QJsonDocument(data).toJson(QJsonDocument::Compact));
    finished(folder, data);
} catch (const std::exception &e) {
    failed(QString::fromUtf8(e.what()));
}
} // namespace db17
