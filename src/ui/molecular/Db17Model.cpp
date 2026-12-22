#include "Db17Model.h"
#include "molecular/MolecularSimulation.h"
#include "ui/UiScale.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProgressBar>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

namespace db17 {
namespace {
const auto revision = QStringLiteral("f2e21800bc2ea3571901d20fae467e22d909a36c");
const auto model = QStringLiteral("Database/17.ideal_zwitterionic");
const QStringList tables{"info.txt", "ck1.txt", "ck3.txt"};
constexpr int maxTableBytes = 8192;
}

QString cacheRoot()
{
    const auto data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return data.isEmpty() ? QString() : data + "/Models/DB17-" + revision.left(7);
}

FetchResult fetchTables(QWidget *parent, const QString &root, QNetworkAccessManager &network)
{
    if (root.isEmpty()) return FetchResult::Failed;
    if (mol::validDb17(root)) return FetchResult::Ready;
    QTemporaryDir stage;
    if (!stage.isValid()) return FetchResult::Failed;

    // Fetch data only from the authors' pinned revision. No layout or vectors
    // are sent. The native solver verifies all three hashes before caching.
    const auto url = "https://raw.githubusercontent.com/vlsi-nanocomputing/SCERPA/" + revision + "/" + model + "/";
    QDialog dialog(parent);
    dialog.setObjectName("db17Download");
    dialog.setWindowTitle(UiScale::bilingual("Molecular Models", "分子模型"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(UiScale::bilingual(
        "Downloading DB17 charge tables from the SCERPA authors on GitHub…",
        "正在从 SCERPA 作者的 GitHub 仓库获取 DB17 电荷数据…")));
    auto *progress = new QProgressBar;
    progress->setRange(0, tables.size());
    progress->setValue(0);
    layout->addWidget(progress);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QList<QNetworkReply *> replies;
    bool failed = false;
    auto fail = [&] {
        failed = true;
        dialog.reject();
    };
    for (const auto &name : tables) {
        QNetworkRequest request{QUrl(url + name)};
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        auto *reply = network.get(request);
        replies.append(reply);
        reply->setReadBufferSize(maxTableBytes + 1);
        QObject::connect(reply, &QNetworkReply::readyRead, &dialog, [reply] {
            if (reply->bytesAvailable() > maxTableBytes) reply->abort();
        });
        QObject::connect(reply, &QNetworkReply::finished, &dialog, [&, reply, name] {
            if (reply->error() != QNetworkReply::NoError ||
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200)
                return fail();
            const auto bytes = reply->read(maxTableBytes + 1);
            QFile file(stage.filePath(name));
            if (bytes.isEmpty() || bytes.size() > maxTableBytes || !file.open(QIODevice::WriteOnly) ||
                file.write(bytes) != bytes.size() || !file.flush()) return fail();
            progress->setValue(progress->value() + 1);
            if (progress->value() == tables.size()) dialog.accept();
        });
    }
    QTimer::singleShot(15000, &dialog, fail);
    const bool accepted = dialog.exec() == QDialog::Accepted;
    for (auto *reply : replies) {
        reply->disconnect(&dialog);
        if (reply->isRunning()) reply->abort();
        reply->deleteLater();
    }
    if (failed) return FetchResult::Failed;
    if (!accepted) return FetchResult::Cancelled;
    const QDir dest(QDir(root).filePath(model));
    if (!mol::validDb17(stage.path()) || !QDir().mkpath(dest.absolutePath())) return FetchResult::Failed;
    for (const auto &name : tables) {
        QFile file(stage.filePath(name));
        QSaveFile out(dest.filePath(name));
        if (!file.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly) ||
            out.write(file.readAll()) != file.size() || !out.commit()) return FetchResult::Failed;
    }
    return mol::validDb17(root) ? FetchResult::Ready : FetchResult::Failed;
}
} // namespace db17
