#pragma once

#include <QJsonObject>
#include <QObject>

class QProcess;

namespace chatfcn {

// One immutable request, one private directory. The model has no process API.
class Experiment final : public QObject
{
    Q_OBJECT
public:
    explicit Experiment(QObject *parent = nullptr) : QObject(parent) {}
    ~Experiment() override;
    bool busy() const { return process != nullptr; }
    void start(const QJsonObject &request);
    void cancel();
signals:
    void completed(const QJsonObject &result, const QString &directory);
private:
    QProcess *process = nullptr;
};

}
