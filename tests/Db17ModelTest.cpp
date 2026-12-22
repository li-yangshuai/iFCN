#include "ui/molecular/Db17Model.h"
#include "molecular/MolecularSimulation.h"
#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <cstring>

namespace {
void check(bool ok, const char *error)
{
    if (!ok) qFatal("%s", error);
}

class Reply final : public QNetworkReply
{
public:
    Reply(const QNetworkRequest &request, QObject *parent) : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
        open(QIODevice::ReadOnly);
    }
    QByteArray data;
    void abort() override { setError(OperationCanceledError, "Cancelled"); setFinished(true); }
    qint64 bytesAvailable() const override { return data.size() + QNetworkReply::bytesAvailable(); }
    qint64 readData(char *buffer, qint64 size) override
    {
        if (data.isEmpty()) return -1;
        const int count = int(qMin<qint64>(size, data.size()));
        std::memcpy(buffer, data.constData(), count);
        data.remove(0, count);
        return count;
    }
    void finish() { emit readyRead(); setFinished(true); emit finished(); }
};

class Network final : public QNetworkAccessManager
{
public:
    QStringList names;
    QString source;
    bool hold = false;
    QList<Reply *> pending;
    QNetworkReply *createRequest(Operation operation, const QNetworkRequest &request, QIODevice *) override
    {
        const auto name = request.url().fileName();
        const auto url = QStringLiteral("https://raw.githubusercontent.com/vlsi-nanocomputing/SCERPA/"
                                        "f2e21800bc2ea3571901d20fae467e22d909a36c/Database/17.ideal_zwitterionic/");
        check(operation == GetOperation && request.url() == QUrl(url + name) &&
              request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt() == QNetworkRequest::ManualRedirectPolicy,
              "DB17 requests must use the pinned SCERPA release without redirects.");
        names.append(name);
        auto *reply = new Reply(request, this);
        if (hold) {
            pending.append(reply);
            return reply;
        }
        if (source.isEmpty()) {
            reply->data = "unverified data";
        } else {
            QFile file(QDir(source).filePath(name));
            check(file.open(QIODevice::ReadOnly), "Cannot read the local SCERPA test fixture.");
            reply->data = file.readAll();
        }
        QTimer::singleShot(0, reply, &Reply::finish);
        return reply;
    }
};
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir work;
    check(work.isValid(), "Cannot create a temporary DB17 cache.");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    const auto root = work.filePath("cache");
    using db17::FetchResult;
    Network network;
    auto fetch = [&] { return db17::fetchTables(nullptr, root, network); };
    check(fetch() == FetchResult::Failed && !QDir(root).exists(), "Invalid tables entered the cache.");
    network.names.sort();
    check(network.names == QStringList{"ck1.txt", "ck3.txt", "info.txt"}, "Expected exactly three DB17 requests.");

    network.hold = true;
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        check(dialog && dialog->objectName() == "db17Download", "Missing DB17 progress dialog.");
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Cancel)->click();
    });
    check(fetch() == FetchResult::Cancelled && !QDir(root).exists(), "Cancel must discard the download.");
    check(network.pending.size() == 3, "Expected three pending downloads.");
    for (auto *reply : network.pending)
        check(reply->error() == QNetworkReply::OperationCanceledError, "Download still active after cancellation.");

    const auto path = qEnvironmentVariable("IFCN_SCERPA_ROOT");
    if (!path.isEmpty()) {
        QDir source(path);
        if (source.exists("Database")) source.cd("Database");
        if (source.exists("17.ideal_zwitterionic")) source.cd("17.ideal_zwitterionic");
        network.source = source.absolutePath();
        network.hold = false;
        network.names.clear();
        check(fetch() == FetchResult::Ready && mol::validDb17(root), "Valid local DB17 tables were rejected.");
        check(fetch() == FetchResult::Ready && network.names.size() == 3, "The cached model was fetched again.");
    }
}
