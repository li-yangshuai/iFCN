#pragma once

#include "LayoutOptions.h"
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>

// One job per run. Each process reads files from the job's private directory.
// A failed run cannot pick up a previous solver result.
class SequentialLayout final : public QObject {
    Q_OBJECT
public:
    explicit SequentialLayout(QObject *parent);
    ~SequentialLayout() override;
    static QString validate(const LayoutOptions &options);
    void start(const QString &filePath, const LayoutOptions &options);

signals:
    void cutNetlistReady(const QString &path);
    void progress(const QString &detail);
    void failed(const QString &reason);
    void finished(const QString &ifcnPath);

private:
    enum class Stage { Synthesis, Import, Routing };
    void launch(Stage next, const QString &program, const QStringList &args);
    void advance(int code, QProcess::ExitStatus status);
    void route(const QString &input, const QStringList &boundaries);
    void publish();

    LayoutOptions settings;
    QTemporaryDir working;
    QProcess process;
    Stage stage = Stage::Routing;
    QString outputBase;
};
