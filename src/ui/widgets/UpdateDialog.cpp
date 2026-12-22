#include "UpdateDialog.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <QVersionNumber>

namespace UpdateDialog {
namespace {
const QString releases = QStringLiteral("https://github.com/li-yangshuai/iFCN/releases");
const QUrl latest(QStringLiteral("https://api.github.com/repos/li-yangshuai/iFCN/releases/latest"));

QString platformInstaller()
{
    const QString cpu = QSysInfo::buildCpuArchitecture();
#if defined(Q_OS_WIN)
    if (cpu == "x86_64") return "iFCN-windows-x86_64-setup.exe";
#elif defined(Q_OS_MACOS)
    if (cpu == "arm64") return "iFCN-macos-arm64.dmg";
#elif defined(Q_OS_LINUX)
    if (cpu == "x86_64" && QSysInfo::productType() == "ubuntu" &&
        QSysInfo::productVersion() == "24.04") return "iFCN-ubuntu-24.04-amd64.deb";
#endif
    return {};
}

QVersionNumber versionNumber(const QString &value)
{
    static const QRegularExpression pattern(R"(\A[0-9]{1,9}\.[0-9]{1,9}(?:\.[0-9]{1,9})?\z)");
    if (!pattern.match(value).hasMatch()) return {};
    const auto version = QVersionNumber::fromString(value);
    return QVersionNumber(version.majorVersion(), version.minorVersion(), version.microVersion());
}
}

bool validDownloadUrl(const QUrl &url)
{
    return url.isValid() && url.scheme() == "https" && url.port(443) == 443 &&
           !url.authority().contains('@') &&
           (url.host() == "github.com" || url.host() == "release-assets.githubusercontent.com" ||
            url.host() == "objects.githubusercontent.com");
}

Status parseRelease(const QByteArray &json, const QString &current, const QString &assetName,
                    Release &result)
{
    result = {};
    const auto root = QJsonDocument::fromJson(json).object();
    const auto tag = root["tag_name"].toString();
    const auto version = versionNumber(tag.mid(1));
    const auto installed = versionNumber(current);
    if (root["draft"].toBool(true) || root["prerelease"].toBool(true) ||
        !tag.startsWith('v') || version.isNull() || installed.isNull() || !root["assets"].isArray())
        return Status::Invalid;
    if (version <= installed) return Status::Current;
    result.version = version.toString();
    if (assetName.isEmpty()) return Status::Unavailable;
    for (const auto &item : root["assets"].toArray()) {
        const auto asset = item.toObject();
        if (asset["name"].toString() != assetName || asset["state"].toString() != "uploaded")
            continue;
        const auto digest = asset["digest"].toString();
        const auto url = asset["browser_download_url"].toString();
        const int size = asset["size"].toInt();
        static const QRegularExpression sha256(R"(\Asha256:[0-9a-fA-F]{64}\z)");
        if (size <= 0 || !sha256.match(digest).hasMatch() ||
            url != releases + "/download/" + tag + "/" + assetName)
            return Status::Invalid;
        result = {version.toString(), assetName, QUrl(url), digest.mid(7).toLatin1().toLower(), size};
        return Status::Available;
    }
    return Status::Unavailable;
}

namespace {
class Dialog final : public QDialog
{
public:
    explicit Dialog(QWidget *parent, bool silent = false, QNetworkAccessManager *transport = nullptr)
        : QDialog(parent), network(transport ? transport : new QNetworkAccessManager(this)),
          background(silent)
    {
        setWindowTitle(tr("Check for Updates"));
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(tr("Installed version   iFCN %1").arg(current)));
        message->setTextFormat(Qt::PlainText);
        message->setWordWrap(true);
        message->setText(tr("Checking GitHub for updates…"));
        layout->addWidget(message);
        progress->setRange(0, 0);
        layout->addWidget(progress);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        auto *browse = buttons->addButton(tr("View Releases"), QDialogButtonBox::ActionRole);
        browse->setToolTip(tr("Open the latest release notes and installers on GitHub."));
        connect(browse, &QPushButton::clicked, this, [] {
            QDesktopServices::openUrl(QUrl(releases + "/latest"));
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        install = buttons->addButton(tr("Download and Install"), QDialogButtonBox::ActionRole);
        install->setToolTip(tr("Download and verify the update, then start the installer. Save your work first."));
        layout->addWidget(buttons);
        const auto preferred = UiScale::windowSize(this, {430, 160});
        if (minimumSizeHint().width() > preferred.width())
            buttons->setOrientation(Qt::Vertical);
        install->hide();
        connect(install, &QPushButton::clicked, this, [this] {
            install->hide();
            if (!stage.isValid()) return fail(tr("Cannot create a temporary folder."));
            file.setFileName(stage.filePath(release.fileName));
            if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                return fail(file.errorString());
            progress->setRange(0, 100);
            progress->setValue(0);
            progress->show();
            message->setText(tr("Downloading iFCN %1…").arg(release.version));
            fetch(release.url, true);
        });
        resize(preferred.width(), sizeHint().height());
        fetch(latest, false);
    }

    ~Dialog() override { cancelRequest(); }

    void reject() override
    {
        cancelRequest();
        QDialog::reject();
    }

    Release release;
    QTemporaryDir stage;
    QFile file;

private:
    const QString current = QCoreApplication::applicationVersion();
    QNetworkAccessManager *network;
    bool background;
    QNetworkReply *reply = nullptr;
    QByteArray metadata;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    QLabel *message = new QLabel;
    QProgressBar *progress = new QProgressBar;
    QPushButton *install = nullptr;

    void cancelRequest()
    {
        if (!reply) return;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
        reply = nullptr;
    }

    void fail(const QString &error)
    {
        if (background) return deleteLater();
        progress->hide();
        message->setText(error);
    }

    void fetch(const QUrl &url, bool download)
    {
        QNetworkRequest req(url);
        req.setRawHeader("User-Agent", "iFCN/" + current.toLatin1());
        req.setRawHeader("Accept", download ? "application/octet-stream" : "application/vnd.github+json");
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        req.setTransferTimeout(30000);
#endif
        reply = network->get(req);
        // A trickling response can defeat an inactivity timeout. Cap the whole
        // metadata lookup, including DNS and TLS, without limiting downloads.
        if (!download) QTimer::singleShot(15000, reply, &QNetworkReply::abort);
        reply->setReadBufferSize(1024 * 1024);
        connect(reply, &QNetworkReply::redirected, this, [this, download](const QUrl &next) {
            if (download && validDownloadUrl(next)) reply->redirectAllowed();
            else reply->abort();
        });
        connect(reply, &QNetworkReply::readyRead, this, [this, download] {
            if (!readChunk(download)) reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, download] {
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status == 200 &&
                            readChunk(download);
            reply->deleteLater();
            reply = nullptr;
            progress->hide();
            if (!ok) {
                if (status == 404 && !download) return fail(tr("No stable release is available yet."));
                return fail(tr("Update request failed. Check your connection or open View Releases."));
            }
            if (!download) return showRelease();
            if (!file.flush() || file.size() != release.size || hash.result().toHex() != release.sha256)
                return fail(tr("The installer failed verification. Nothing was installed."));
            file.close();
            accept();
        });
    }

    bool readChunk(bool download)
    {
        const QByteArray chunk = reply->readAll();
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) return true;
        if (!download) {
            metadata += chunk;
            return metadata.size() <= 2 * 1024 * 1024;
        }
        if (file.pos() + chunk.size() > release.size || file.write(chunk) != chunk.size())
            return false;
        hash.addData(chunk);
        progress->setValue(int(100 * file.pos() / release.size));
        return true;
    }

    void showRelease()
    {
        const bool notify = background;
        const Status status = parseRelease(metadata, current, platformInstaller(), release);
        if (background) {
            if ((status != Status::Available && status != Status::Unavailable) ||
                !UiScale::settings().value("updates/automatic", true).toBool() ||
                !parentWidget()->isVisible()) return deleteLater();
            background = false;
            setWindowTitle(tr("Update Available"));
            setAttribute(Qt::WA_ShowWithoutActivating);
        }
        switch (status) {
        case Status::Available:
            message->setText(tr("iFCN %1 is available (%2 MB). Save your work before restarting.")
                             .arg(release.version).arg(release.size / 1e6, 0, 'f', 1));
            install->show();
            break;
        case Status::Current:
            message->setText(tr("iFCN is up to date."));
            break;
        case Status::Unavailable:
            fail(tr("iFCN %1 is available. Open View Releases for other installation options.")
                 .arg(release.version));
            break;
        case Status::Invalid:
            fail(tr("Could not verify the release information. Open View Releases for details."));
            break;
        }
        if (notify) show();
    }
};

// Use the normal close path so every modified tab gets its save prompt.
bool closeAndLaunch(QWidget *window, const QString &program, const QStringList &args)
{
    const bool quitOnClose = QApplication::quitOnLastWindowClosed();
    QApplication::setQuitOnLastWindowClosed(false);
    const bool closed = window->close();
    QApplication::setQuitOnLastWindowClosed(quitOnClose);
    if (!closed) return false;
    if (!QProcess::startDetached(program, args)) {
        window->show();
        QMessageBox::warning(window, "iFCN", QObject::tr("Could not start the update. Please use View Releases."));
        return false;
    }
    QApplication::quit();
    return true;
}

#ifdef Q_OS_LINUX
bool installDeb(QWidget *parent, const QString &helper, const Dialog &dialog)
{
    QProcess process;
    QMessageBox waiting(QMessageBox::Information, "iFCN",
                        QObject::tr("Installing iFCN… Approve the system prompt to continue."),
                        QMessageBox::NoButton, parent);
    waiting.setWindowFlag(Qt::WindowCloseButtonHint, false);
    auto *button = waiting.addButton(QMessageBox::Ok);
    button->setEnabled(false);
    QObject::connect(&process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                     &waiting, &QDialog::accept);
    process.start(helper, {dialog.file.fileName(), QString::fromLatin1(dialog.release.sha256),
                           dialog.release.version});
    if (!process.waitForStarted()) return false;
    if (process.state() != QProcess::NotRunning) waiting.exec();
    return process.state() == QProcess::NotRunning && process.exitStatus() == QProcess::NormalExit &&
           process.exitCode() == 0;
}
#endif

void installVerified(QWidget *parent, Dialog &dialog)
{
    const QString bin = QCoreApplication::applicationDirPath();
    const QString installer = dialog.file.fileName();
#if defined(Q_OS_WIN)
    const QDir root(QDir::cleanPath(bin + "/.."));
    if (root.exists("iFCN.exe") && !root.entryList({"unins*.exe"}, QDir::Files).isEmpty()) {
        if (closeAndLaunch(parent, installer,
                           {"/SP-", "/SILENT", "/NORESTART", "/NOCLOSEAPPLICATIONS",
                            "/IFCNUPDATE=" + QString::number(QCoreApplication::applicationPid()),
                            "/DIR=" + QDir::toNativeSeparators(root.absolutePath())}))
            dialog.stage.setAutoRemove(false);
        return;
    }
#elif defined(Q_OS_MACOS)
    const QString app = QDir::cleanPath(bin + "/../..");
    const QString script = app + "/Contents/Resources/update-macos.sh";
    if (app.endsWith(".app") && QFileInfo::exists(script) && QFileInfo(QFileInfo(app).path()).isWritable()) {
        if (closeAndLaunch(parent, "/bin/bash",
                           {script, QString::number(QCoreApplication::applicationPid()), app,
                            installer, dialog.release.version, QString::fromLatin1(dialog.release.sha256)}))
            dialog.stage.setAutoRemove(false);
        return;
    }
#elif defined(Q_OS_LINUX)
    const QString helper = bin + "/ifcn-update";
    if (bin == "/usr/lib/ifcn/bin" && QFileInfo(helper).isExecutable()) {
        if (!installDeb(parent, helper, dialog)) {
            QMessageBox::warning(parent, "iFCN", QObject::tr("Installation was cancelled or failed. "
                                 "Check your permissions and try again."));
        } else if (QMessageBox::question(parent, "iFCN", QObject::tr("Update installed. Restart iFCN now?"))
                   == QMessageBox::Yes) {
            closeAndLaunch(parent, "/usr/bin/ifcn", {});
        }
        return;
    }
#endif
    // Portable copies and read-only app bundles require an interactive install.
    dialog.stage.setAutoRemove(false);
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(installer)))
        QMessageBox::information(parent, "iFCN", QObject::tr("Open the verified installer at\n%1").arg(installer));
}

const char automaticDialog[] = "automaticUpdateDialog";
const char lastCheck[] = "updates/lastCheckUtc";
}

void check(QWidget *parent)
{
    // A user-initiated check takes precedence over a pending startup lookup.
    if (auto *existing = parent->window()->findChild<QDialog *>(automaticDialog)) {
        if (existing->isVisible()) {
            existing->raise();
            existing->activateWindow();
            return;
        }
        existing->reject();
    }
    UiScale::settings().setValue(lastCheck, QDateTime::currentSecsSinceEpoch());
    Dialog dialog(parent);
    if (dialog.exec() == QDialog::Accepted) installVerified(parent, dialog);
}

void checkOnStartup(QWidget *window, QNetworkAccessManager *transport)
{
    auto &settings = UiScale::settings();
    if (!window->isVisible() || !settings.value("updates/automatic", true).toBool()) return;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 last = settings.value(lastCheck).toLongLong();
    // A corrected system clock must not suppress checks indefinitely.
    if (last <= now && last > now - 24 * 60 * 60) return;
    settings.setValue(lastCheck, now);
    auto *dialog = new Dialog(window, true, transport);
    dialog->setObjectName(automaticDialog);
    QObject::connect(dialog, &QDialog::finished, dialog, [window, dialog](int result) {
        if (result == QDialog::Accepted) installVerified(window, *dialog);
        dialog->deleteLater();
    });
}
}
