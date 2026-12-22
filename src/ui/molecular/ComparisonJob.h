#pragma once

#include "molecular/MolecularSimulation.h"
#include <QDir>
#include <QJsonObject>
#include <QProcess>
#include <functional>

namespace db17
{
enum class Reference { FullFFT, ScerpaRecord, ScerpaRun, CircuitRun };
// A job owns its child process and takes a snapshot of the inputs at launch.
// No result is published until the backend has finished and the QLL is checked.
class Job final : public QObject
{
public:
    explicit Job(QObject *parent);
    ~Job() override;
    static QDir backendRoot();
    static QString python();
    static QString modelRoot(const QString &selection);
    static QString database();
    static QString geometryPath(const QString &name);
    void start(const QString &name, const mol::Design &design, const mol::Simulation &sim,
               bool cached, bool adaptiveOnly, Reference reference, const QString &device);
    void cancel();
    bool running() const { return process.state() != QProcess::NotRunning; }
    std::function<void(QString)> progress;
    std::function<void(QString, QJsonObject)> finished;
    std::function<void(QString)> failed;
private:
    QProcess process;
    QByteArray xml, log;
    QString folder;
    bool cancelled = false;
    Reference referenceMode = Reference::FullFFT;
    void readOutput();
    void complete(int code, QProcess::ExitStatus status);
};
} // namespace db17
