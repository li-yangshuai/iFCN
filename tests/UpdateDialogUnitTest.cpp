#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/widgets/UpdateDialog.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>

namespace {
using UpdateDialog::Release;
using UpdateDialog::Status;

const QString installer = "iFCN-windows-x86_64-setup.exe";
const QString downloadRoot = "https://github.com/li-yangshuai/iFCN/releases/download/";
const QString digest = QString("0123456789abcdef").repeated(4);

QJsonObject asset(const QString &tag, const QString &name)
{
    return {{"name", name}, {"state", "uploaded"}, {"size", 123456},
            {"digest", "sha256:" + digest},
            {"browser_download_url", downloadRoot + tag + "/" + name}};
}

QJsonObject release(const QString &tag)
{
    return {{"tag_name", tag}, {"draft", false}, {"prerelease", false},
            {"assets", QJsonArray{asset(tag, "iFCN-macos-arm64.dmg"), asset(tag, installer)}}};
}

Status parse(const QJsonObject &object, Release &result, const QString &current = "0.9.9",
             const QString &name = installer)
{
    return UpdateDialog::parseRelease(QJsonDocument(object).toJson(), current, name, result);
}

void checkVersions()
{
    Release result;
    const auto stable = release("v0.10");
    assert(parse(stable, result) == Status::Available);
    assert(result.version == "0.10.0");
    assert(result.fileName == installer);
    assert(result.url == QUrl(downloadRoot + "v0.10/" + installer));
    assert(result.sha256 == digest.toLatin1());
    assert(result.size == 123456);
    assert(parse(stable, result, "0.10") == Status::Current);
    assert(result.fileName.isEmpty() && result.url.isEmpty() && result.sha256.isEmpty());
    assert(parse(stable, result, "0.10.0") == Status::Current);
    assert(parse(stable, result, "0.10.1") == Status::Current);
    assert(parse(release("v0.9.12"), result, "0.10.0") == Status::Current);
    assert(parse(release("v0.10.1"), result, "0.10.0") == Status::Available);
    assert(result.version == "0.10.1");
    assert(parse(release("v0.10.10"), result, "0.10.9") == Status::Available);
    assert(parse(release("v0.11"), result, "0.10.0") == Status::Available);
    assert(result.version == "0.11.0");
    assert(parse(release("v0.11"), result, "0.11.0") == Status::Current);
    assert(parse(release("v0.11.1"), result, "0.11.0") == Status::Available);
    assert(result.version == "0.11.1");
    assert(parse(release("v0.11.1"), result, "0.11.1") == Status::Current);
    assert(parse(release("v0.11.2"), result, "0.11.1") == Status::Available);
    assert(result.version == "0.11.2");
    assert(parse(release("v0.11.2"), result, "0.11.2") == Status::Current);
    assert(parse(stable, result, "0.9.9", {}) == Status::Unavailable);
    assert(parse(stable, result, "0.9.9", "iFCN-ubuntu-24.04-amd64.deb") == Status::Unavailable);
    auto empty = stable;
    empty["assets"] = QJsonArray{};
    assert(parse(empty, result) == Status::Unavailable);
}

void checkInvalidReleases()
{
    Release result;
    for (const auto *json : {"{", "[]", "{}"})
        assert(UpdateDialog::parseRelease(json, "0.9.9", installer, result) == Status::Invalid);
    assert(parse(release("v0.10"), result, "invalid") == Status::Invalid);
    for (const auto *tag : {"0.10", "v0.10-beta", "v0.10.1.1", "v0.x", "v1", "latest"})
        assert(parse(release(tag), result) == Status::Invalid);
    for (const auto *flag : {"draft", "prerelease"}) {
        auto data = release("v0.10");
        data[flag] = true;
        assert(parse(data, result) == Status::Invalid);
        data.remove(flag);
        assert(parse(data, result) == Status::Invalid);
    }

    const auto withField = [&](const QString &key, const QJsonValue &value) {
        auto data = release("v0.10");
        auto file = asset("v0.10", installer);
        file[key] = value;
        data["assets"] = QJsonArray{file};
        return parse(data, result);
    };
    assert(withField("digest", "sha256:" + digest.toUpper()) == Status::Available);
    assert(result.sha256 == digest.toLatin1());
    assert(withField("digest", QJsonValue::Undefined) == Status::Invalid);
    assert(withField("digest", "sha1:" + digest) == Status::Invalid);
    assert(withField("digest", "sha256:" + digest.left(63)) == Status::Invalid);
    assert(withField("digest", "sha256:" + QString(64, 'z')) == Status::Invalid);
    assert(withField("size", 0) == Status::Invalid);
    assert(withField("size", -1) == Status::Invalid);
    assert(withField("state", "starter") == Status::Unavailable);
    assert(withField("browser_download_url", "https://example.org/" + installer) == Status::Invalid);
    assert(withField("browser_download_url", downloadRoot + "v0.9/" + installer) == Status::Invalid);
    assert(withField("browser_download_url", downloadRoot + "v0.10/other.exe") == Status::Invalid);
    assert(withField("browser_download_url",
                     "https://github.com/other/iFCN/releases/download/v0.10/" + installer)
           == Status::Invalid);
}

void checkDownloadUrls()
{
    using UpdateDialog::validDownloadUrl;
    assert(validDownloadUrl(QUrl(downloadRoot + "v0.10/" + installer)));
    assert(validDownloadUrl(QUrl("https://github.com:443/asset")));
    assert(validDownloadUrl(QUrl("https://release-assets.githubusercontent.com/asset?sig=test")));
    assert(validDownloadUrl(QUrl("https://objects.githubusercontent.com/asset")));
    for (const auto *url : {"", "/relative", "http://github.com/file", "file:///tmp/installer",
                            "https://github.com:8443/file", "https://user@github.com/file",
                            "https://:password@github.com/file", "https://github.com.example.org/file",
                            "https://github.com@example.org/file", "https://raw.githubusercontent.com/file",
                            "https://untrusted.release-assets.githubusercontent.com/file"})
        assert(!validDownloadUrl(QUrl(url)));
}

void checkHelpAndRestart()
{
    TabbedMainWindow window;
    window.show();
    QApplication::processEvents();
    auto *tabs = qobject_cast<QStackedWidget *>(window.centralWidget());
    assert(tabs && tabs->currentWidget());
    auto *help = tabs->currentWidget()->findChild<QMenu *>("helpMenu");
    assert(help && help->title().remove('&') == "Help");
    auto *action = help->findChild<QAction *>("checkForUpdates");
    assert(action && help->actions().contains(action));
    assert(action->isVisible() && action->isEnabled());
    assert(action->text().remove('&').startsWith("Check for Updates"));

    // Restart uses the host window's close event. Either tab must be able to veto it.
    auto *design = tabs->currentWidget();
    design->setWindowModified(true);
    window.openNewTab();
    auto *editor = tabs->currentWidget();
    auto *source = editor->findChild<QPlainTextEdit *>("verilogSourceEditor");
    assert(source && editor != design);
    source->insertPlainText("module demo; endmodule");
    const auto cancelRestart = [&](QWidget *expectedTab) {
        QTimer::singleShot(0, &window, [] {
            auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            assert(prompt && prompt->button(QMessageBox::Cancel));
            prompt->button(QMessageBox::Cancel)->click();
        });
        assert(!window.close());
        assert(window.isVisible() && tabs->currentWidget() == expectedTab);
    };
    cancelRestart(design);
    assert(design->isWindowModified());
    design->setWindowModified(false);
    cancelRestart(editor);
    assert(source->document()->isModified() && source->toPlainText() == "module demo; endmodule");
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-updates-test");
    checkVersions();
    checkInvalidReleases();
    checkDownloadUrls();
    checkHelpAndRestart();
}
