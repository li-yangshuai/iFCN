#include "ChatTestService.h"
#include "ui/chatfcn/ChatModel.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>

namespace {
using chatfcn::ChatModel;

template<typename Predicate>
void waitFor(Predicate ready)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready()) {
        assert(elapsed.elapsed() < 3000);
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}
}

int main(int argc, char **argv)
{
    QTemporaryDir temp;
    assert(temp.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QApplication app(argc, argv);
    Service service;
    qputenv("IFCN_CHATFCN_ENDPOINT", service.endpoint);
    qputenv("IFCN_CHATFCN_MODEL", "example-model");
    qputenv("IFCN_CHATFCN_API_KEY", "temporary-secret");
    ChatModel client, secondTab;
    assert(client.configured() && client.label().contains("example-model"));
    assert(client.modelNames() == QStringList{"example-model"});
    assert(!client.selectModel("unknown"));
    int completions = 0, failures = 0, changed = 0;
    QString result;
    QObject::connect(&client, &ChatModel::succeeded, [&](const QString &text) {
        ++completions;
        result = text;
    });
    QObject::connect(&client, &ChatModel::failed, [&](const QString &text) {
        ++failures;
        assert(!text.contains("secret"));
        result = text;
    });
    QObject::connect(&secondTab, &ChatModel::configurationChanged, [&] { ++changed; });
    const QJsonArray messages{QJsonObject{{"role", "user"}, {"content", QStringLiteral("异或门")}}};
    client.send(messages);
    waitFor([&] { return completions == 1; });
    assert(!failures && result == QStringLiteral("设计草稿"));
    assert(service.headers.startsWith("POST /v1/chat/completions HTTP/1."));
    assert(service.headers.toLower().contains("authorization: bearer temporary-secret"));
    const auto request = QJsonDocument::fromJson(service.body).object();
    assert(request["messages"].toArray() == messages && request["model"] == "example-model");
    assert(!request["stream"].toBool(true) && !service.body.contains("secret"));

    const auto success = service.answer;
    const auto fails = [&] {
        const int before = failures;
        client.send(messages);
        waitFor([&] { return failures == before + 1; });
    };
    service.status = "401 Unauthorized";
    service.answer = "temporary-secret";
    fails();
    assert(result.contains("401"));
    service.status = "307 Redirect\r\nLocation: " + service.endpoint + "/other";
    fails();
    assert(result.contains("307") && service.requests == 3);
    service.status = "200 OK";
    service.answer = "invalid-json";
    fails();
    service.answer = R"({"choices":[{"message":{"content":"partial"},"finish_reason":"length"}]})";
    fails();
    service.answer = QByteArray(2 * 1024 * 1024 + 1, 'a');
    fails();
    assert(result.contains("2 MiB"));

    service.hold = true;
    client.send(messages);
    waitFor([&] { return service.requests == 7; });
    client.cancel();
    assert(completions == 1 && failures == 5);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    client.send(messages);
    waitFor([&] { return service.requests == 8; });
    auto *timeout = client.findChild<QTimer *>("chatRequestTimeout");
    assert(timeout);
    timeout->start(1);
    waitFor([&] { return failures == 6; });

    // Saving the profile while a key is loaded must persist only the public fields.
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    assert(client.configure(nullptr) && !changed);
    auto &settings = UiScale::settings();
    settings.sync();
    QFile prefs(settings.fileName());
    assert(prefs.open(QIODevice::ReadOnly));
    const auto saved = prefs.readAll();
    assert(saved.contains("example-model") && saved.contains(service.endpoint) && !saved.contains("secret"));
    prefs.close();

    client.send(messages);
    waitFor([&] { return service.requests == 9; });
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        auto *endpoint = dialog->findChild<QLineEdit *>("chatEndpoint");
        auto *model = dialog->findChild<QComboBox *>("chatModelName");
        assert(model->isEditable() && model->count() == 1);
        auto *key = dialog->findChild<QLineEdit *>("chatApiKey");
        auto *ok = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        assert(key->echoMode() == QLineEdit::Password);
        const auto original = endpoint->text();
        for (const auto *invalid : {"http://remote.test/api", "https://secret@model.test/api",
                                    "https://model.test/api?key=secret", "file:///tmp/test"}) {
            endpoint->setText(invalid);
            assert(key->text().isEmpty());
            ok->click();
            assert(dialog->isVisible());
        }
        endpoint->setText(original + "/another");
        assert(model->count() == 0 && model->currentText().isEmpty());
        model->setEditText("other-model");
        ok->click();
    });
    assert(secondTab.configure(nullptr) && changed == 1 && client.configured());
    service.hold = false;
    service.answer = success;
    client.send(messages);
    waitFor([&] { return completions == 2; });
    assert(failures == 6 && !service.headers.toLower().contains("authorization:"));
    assert(service.headers.startsWith("POST /v1/chat/completions/another "));

    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        dialog->findChild<QLineEdit *>("chatApiKey")->setText("second-secret");
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    assert(client.configure(nullptr) && changed == 2);
    service.answer = R"({"choices":[{"message":{"content":"Bearer second-secret and second-secret"}}]})";
    client.send(messages);
    waitFor([&] { return completions == 3; });
    assert(!service.body.contains("secret") && service.headers.contains("second-secret"));
    assert(result == QStringLiteral("Bearer ••• and •••"));

    // Model choices are scoped to the exact URL, including its path.
    assert(client.modelNames() == QStringList{"other-model"});
    assert(!client.selectModel("example-model"));
    const auto addModel = [&](const QString &id) {
        QTimer::singleShot(0, [id] {
            auto *dialog = QApplication::activeModalWidget();
            dialog->findChild<QComboBox *>("chatModelName")->setEditText(id);
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        });
        assert(secondTab.configure(nullptr));
    };
    addModel("new-model");
    assert(client.modelNames() == QStringList({"new-model", "other-model"}));
    assert(changed == 3 && client.selectModel("other-model") && changed == 4);
    assert(secondTab.modelNames() == QStringList({"other-model", "new-model"}));
    assert(client.selectModel("other-model") && changed == 4);
    client.send(messages);
    waitFor([&] { return completions == 4; });
    assert(service.headers.contains("second-secret"));
    assert(QJsonDocument::fromJson(service.body).object()["model"] == "other-model");

    for (int i = 1; i <= 13; ++i) addModel("id-" + QString::number(i));
    assert(client.modelNames().size() == 12 && client.modelNames().first() == "id-13");
    assert(!client.selectModel("id-1"));
    assert(settings.value("chatfcn/services/1/models").toStringList() == client.modelNames());
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        auto *services = dialog->findChild<QComboBox *>("chatEndpoints");
        auto *model = dialog->findChild<QComboBox *>("chatModelName");
        assert(services->count() == 2);
        services->setCurrentIndex(1);
        assert(model->count() == 1 && model->currentText() == "example-model");
        assert(dialog->findChild<QLineEdit *>("chatApiKey")->text().isEmpty());
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    assert(client.configure(nullptr));
    assert(!client.selectModel("id-13") && client.modelNames() == QStringList{"example-model"});
    const auto url = QString::fromLatin1(service.endpoint);
    assert(!ChatModel::setSessionKey({}, "piped-secret"));
    assert(!ChatModel::setSessionKey(url + "/other", "piped-secret"));
    assert(!ChatModel::setSessionKey(url, "invalid\nsecret"));
    assert(!ChatModel::setSessionKey(url, {}));
    assert(ChatModel::setSessionKey(url, "piped-secret"));
    service.answer = success;
    secondTab.send(messages);
    waitFor([&] { return service.headers.contains("Bearer piped-secret"); });
    assert(!service.body.contains("piped-secret"));
    settings.sync();
    assert(prefs.open(QIODevice::ReadOnly) && !prefs.readAll().contains("secret"));
}
