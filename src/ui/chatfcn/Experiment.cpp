#include "Experiment.h"
#include "ui/UiScale.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>

namespace chatfcn {
using UiScale::bilingual;
namespace {
QString scriptPath(const QDir &bin)
{
    const QString path = "src/layout/python/ifcn/chatfcn.py";
#ifdef Q_OS_MACOS
    const QString installed = bin.filePath("../Resources/" + path);
#else
    const QString installed = bin.filePath("../" + path);
#endif
    if (QFileInfo::exists(installed)) return installed;
    // Only developer builds should ever run code from the build machine.
    if (QDir(IFCN_PROJECT_BINARY_DIR) == bin || QDir(IFCN_PROJECT_BINARY_DIR) == QDir(bin.filePath("..")))
        return QDir(IFCN_PROJECT_SOURCE_DIR).filePath(path);
    return {};
}

QJsonObject error(const QString &text)
{
    return {{"ok", false}, {"error", text}};
}
}

void Experiment::start(const QJsonObject &request)
{
    if (busy()) return;
    const QDir bin(QCoreApplication::applicationDirPath());
    const QString script = scriptPath(bin);
    QString python = qEnvironmentVariable("IFCN_CHATFCN_PYTHON");
#ifdef Q_OS_WIN
    const QString bundled = bin.absoluteFilePath("../runtime/python/bin/python.exe");
    if (python.isEmpty() && QFileInfo(bundled).isFile()) python = bundled;
#endif
    if (python.isEmpty()) python = QStandardPaths::findExecutable("python3");
#ifdef Q_OS_WIN
    if (python.isEmpty()) python = QStandardPaths::findExecutable("python");
#endif
    if (!QFileInfo(script).isFile() || python.isEmpty()) {
        emit completed(error(bilingual("ChatFCN needs its Python backend and Python 3.10+ (IFCN_CHATFCN_PYTHON).",
            "未找到 ChatFCN 研究后端或 Python 3.10+，可用 IFCN_CHATFCN_PYTHON 指定解释器。")), {});
        return;
    }

    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/ChatFCN";
    QDir().mkpath(base);
    QTemporaryDir out(base + "/run-XXXXXX");
    if (!out.isValid()) {
        emit completed(error(out.errorString()), {});
        return;
    }
    out.setAutoRemove(false);
    const QString dir = out.path();
    auto *p = process = new QProcess(this);
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("IFCN_CHATFCN_API_KEY");
    env.remove("OPENAI_API_KEY");
    p->setProcessEnvironment(env);
    p->setWorkingDirectory(dir);
    p->setStandardErrorFile(QProcess::nullDevice());
    const auto done = [this,p,dir](const QJsonObject &result) {
        if (process != p) return;
        process = nullptr;
        p->deleteLater();
        emit completed(result, dir);
    };
    connect(p, &QProcess::errorOccurred, this, [p,done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) done(error(p->errorString()));
    });
    connect(p, QOverload<int,QProcess::ExitStatus>::of(&QProcess::finished), this,
            [p,done](int code, QProcess::ExitStatus status) {
        const auto result = QJsonDocument::fromJson(p->readAllStandardOutput()).object();
        if (status != QProcess::NormalExit || !result.value("ok").isBool() ||
            (code != 0 && result.value("ok").toBool())) {
            done(error(bilingual("Experiment failed. Check Python 3.10+ and the iFCN tools.",
                                  "实验失败，请检查 Python 3.10+ 与 iFCN 本地工具。")));
        } else {
            done(result);
        }
    });
    connect(p, &QProcess::started, this, [p,request] {
        p->write(QJsonDocument(request).toJson(QJsonDocument::Compact));
        p->closeWriteChannel();
    });
    p->start(python, {"-I", "-B", "-X", "utf8", script, "--build-dir", bin.path(), "--output-dir", dir});
}

void Experiment::cancel()
{
    QProcess *p = process;
    if (!p) return;
    process = nullptr;
    p->disconnect(this);
    connect(p, QOverload<int,QProcess::ExitStatus>::of(&QProcess::finished), p, &QObject::deleteLater);
    if (p->state() == QProcess::Starting) {
        connect(p, &QProcess::started, p, &QProcess::kill);
    } else {
        p->terminate();
    }
    QTimer::singleShot(3500, p, [p] {
        if (p->state() != QProcess::NotRunning) p->kill();
        else p->deleteLater();
    });
}

Experiment::~Experiment()
{
    cancel();
    for (auto *p : findChildren<QProcess *>())
        if (p->state() != QProcess::NotRunning && !p->waitForFinished(2000))
            p->kill();
}
}
