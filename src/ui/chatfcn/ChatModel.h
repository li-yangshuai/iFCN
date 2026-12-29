#pragma once

#include <QByteArray>
#include <QObject>
#include <QStringList>

class QJsonArray;
class QNetworkAccessManager;
class QNetworkReply;
class QWidget;

namespace chatfcn {

// Settings are shared by the application. Each document owns an independent
// transport and supplies only the messages it wants sent on this turn.
class ChatModel final : public QObject {
    Q_OBJECT
public:
    explicit ChatModel(QObject *parent = nullptr);
    ~ChatModel() override;
    static bool setSessionKey(const QString &endpoint, const QByteArray &key);
    bool configured() const;
    QString label() const;
    QStringList modelNames() const; // Active first, scoped to this exact endpoint.
    bool selectModel(const QString &name);
    bool configure(QWidget *parent);
    void send(const QJsonArray &messages);
    void cancel();  // Silent. A cancelled reply can never complete a later turn.

signals:
    void configurationChanged();
    void succeeded(const QString &text);
    void failed(const QString &message);

private:
    bool receive();
    void finish();
    QNetworkAccessManager *network = nullptr;
    QNetworkReply *reply = nullptr;
    QByteArray response;
};

} // namespace chatfcn
