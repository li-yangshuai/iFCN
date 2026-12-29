#include "ChatModel.h"
#include "ui/UiScale.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPushButton>
#include <QSettings>
#include <QTimer>

namespace chatfcn {
namespace {
using UiScale::bilingual;
constexpr int maxRequestBytes = 512 * 1024;
constexpr int maxReplyBytes = 2 * 1024 * 1024;
constexpr int maxRecent = 12;

bool loopback(const QUrl &url)
{
    return url.host() == "localhost" || QHostAddress(url.host()).isLoopback();
}

struct Settings {
    QString endpoint, model;
    QByteArray token;

    QString error() const
    {
        const QUrl url(endpoint, QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty() || url.authority().contains('@') ||
            url.hasQuery() || url.hasFragment() || url.port() == 0 ||
            !(url.scheme() == "https" || (url.scheme() == "http" && loopback(url))))
            return bilingual("Enter an HTTPS endpoint without credentials, query or fragment. HTTP is available on loopback only.",
                             "请输入不含凭据、查询参数或片段的 HTTPS 地址。仅本机回环地址允许 HTTP。");
        if (model.isEmpty() || model.size() > 256)
            return bilingual("Enter a model name (up to 256 characters).", "请输入模型名称（最多 256 个字符）。");
        for (const char c : token)
            if (c < 33 || c > 126)
                return bilingual("The API key must contain printable ASCII without spaces.",
                                 "密钥只能包含非空格的可打印 ASCII 字符。");
        return {};
    }
};

class Profile final : public QObject {
    Q_OBJECT
public:
    Profile()
    {
        auto &prefs = UiScale::settings();
        const int count = qMin(maxRecent, prefs.beginReadArray("chatfcn/services"));
        for (int i = 0; i < count; ++i) {
            prefs.setArrayIndex(i);
            const auto endpoint = prefs.value("endpoint").toString();
            const auto names = prefs.value("models").toStringList();
            for (const auto &name : names.mid(0, maxRecent)) {
                if (Settings{endpoint, name, {}}.error().isEmpty() && !models[endpoint].contains(name))
                    models[endpoint].append(name);
            }
            if (models.contains(endpoint) && !endpoints.contains(endpoint)) endpoints.append(endpoint);
        }
        prefs.endArray();
        const auto saved = prefs.value("chatfcn/endpoint").toString();
        const auto lastModel = prefs.value("chatfcn/model").toString();
        // Also pick up single-model settings written by previous versions.
        remember({saved, lastModel, {}});
        const auto url = qEnvironmentVariable("IFCN_CHATFCN_ENDPOINT").trimmed();
        value.endpoint = url.isEmpty() ? saved : url;
        value.model = qEnvironmentVariable("IFCN_CHATFCN_MODEL", models.value(value.endpoint).value(0)).trimmed();
        // Never pair a key supplied by the environment with a URL from disk.
        if (!url.isEmpty()) value.token = qgetenv("IFCN_CHATFCN_API_KEY");
        remember(value);
    }

    void remember(const Settings &s)
    {
        if (!s.error().isEmpty()) return;
        const auto promote = [](QStringList &list, const QString &entry) {
            list.removeAll(entry);
            list.prepend(entry);
            if (list.size() > maxRecent) list.removeLast();
        };
        if (!endpoints.contains(s.endpoint) && endpoints.size() == maxRecent)
            models.remove(endpoints.last());
        promote(endpoints, s.endpoint);
        promote(models[s.endpoint], s.model);
    }

    void save(const Settings &next)
    {
        if (next.endpoint.isEmpty()) {
            endpoints.clear();
            models.clear();
        } else {
            remember(next);
        }
        auto &prefs = UiScale::settings();
        prefs.setValue("chatfcn/endpoint", next.endpoint);
        prefs.setValue("chatfcn/model", next.model);
        prefs.remove("chatfcn/services");
        prefs.beginWriteArray("chatfcn/services", endpoints.size());
        for (int i = 0; i < endpoints.size(); ++i) {
            prefs.setArrayIndex(i);
            prefs.setValue("endpoint", endpoints[i]);
            prefs.setValue("models", models.value(endpoints[i]));
        }
        prefs.endArray();
        if (value.endpoint != next.endpoint || value.model != next.model || value.token != next.token) {
            value = next;
            emit changed();
        }
    }

    Settings value;
    QStringList endpoints;
    QHash<QString, QStringList> models;
signals:
    void changed();
};

Profile &profile()
{
    static Profile shared;
    return shared;
}
} // namespace

ChatModel::ChatModel(QObject *parent) : QObject(parent)
{
    connect(&profile(), &Profile::changed, this, [this] {
        cancel();
        emit configurationChanged();
    });
}

ChatModel::~ChatModel() { cancel(); }

bool ChatModel::setSessionKey(const QString &endpoint, const QByteArray &key)
{
    auto &session = profile();
    if (endpoint.isEmpty() || endpoint != session.value.endpoint || key.isEmpty()) return false;
    const Settings next{endpoint, session.value.model, key};
    if (!next.error().isEmpty()) return false;
    session.value.token = key;
    emit session.changed();
    return true;
}

bool ChatModel::configured() const { return profile().value.error().isEmpty(); }

QString ChatModel::label() const
{
    if (!configured()) return bilingual("No model configured", "未配置模型");
    const auto &s = profile().value;
    return s.model + " @ " + QUrl(s.endpoint).authority();
}

QStringList ChatModel::modelNames() const
{
    return profile().models.value(profile().value.endpoint);
}

bool ChatModel::selectModel(const QString &name)
{
    if (!configured() || !modelNames().contains(name)) return false;
    auto next = profile().value;
    if (name != next.model) {
        next.model = name;
        profile().save(next);
    }
    return true;
}

bool ChatModel::configure(QWidget *parent)
{
    QDialog dialog(parent);
    dialog.setObjectName("chatModelSettings");
    dialog.setWindowTitle(bilingual("ChatFCN model", "ChatFCN 模型设置"));
    auto *form = new QFormLayout(&dialog);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *hint = new QLabel(bilingual(
        "Enter the full Chat Completions URL. All tabs share the active model. Only recent URLs and "
        "model names are saved. Your API key is kept in memory and sent only to this endpoint for authentication. "
        "Changing the URL clears the key.",
        "请填写兼容 Chat Completions 的完整接口地址。所有标签页共享当前模型，仅保存最近使用的地址和模型名。"
        "API 密钥仅保留在本机内存中，只用于向指定服务认证。修改地址会清空密钥。"));
    hint->setWordWrap(true);
    form->addRow(hint);
    auto &current = profile().value;
    const auto selector = [](const char *name, const QStringList &items) {
        auto *box = new QComboBox;
        box->setObjectName(name);
        box->setEditable(true);
        box->setInsertPolicy(QComboBox::NoInsert);
        box->setCompleter(nullptr);
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->addItems(items);
        return box;
    };
    auto *services = selector("chatEndpoints", profile().endpoints);
    services->setEditText(current.endpoint);
    auto *endpoint = services->lineEdit();
    endpoint->setObjectName("chatEndpoint");
    endpoint->setPlaceholderText("http://127.0.0.1:8000/v1/chat/completions");
    form->addRow(bilingual("Endpoint", "接口地址"), services);
    auto *model = selector("chatModelName", modelNames());
    model->setEditText(current.model);
    model->lineEdit()->setPlaceholderText(bilingual("Choose or enter a model ID", "选择或输入模型 ID"));
    form->addRow(bilingual("Model", "模型名称"), model);
    auto *key = new QLineEdit;
    key->setObjectName("chatApiKey");
    key->setEchoMode(QLineEdit::Password);
    key->setText(QString::fromLatin1(current.token));
    key->setPlaceholderText(bilingual("Optional, in memory only", "可选，仅保存在内存中"));
    form->addRow(bilingual("API key", "API 密钥"), key);
    // setText also clears undo history when changing destinations.
    connect(endpoint, &QLineEdit::textChanged, key, [key, model](const QString &url) {
        key->setText({});
        model->clear();
        model->clearEditText();
        model->addItems(profile().models.value(url.trimmed()));
    });
    auto *warning = new QLabel;
    warning->setWordWrap(true);
    form->addRow(warning);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *clear = buttons->addButton(bilingual("Clear all", "清空全部"), QDialogButtonBox::ResetRole);
    connect(clear, &QPushButton::clicked, &dialog, [=] {
        endpoint->clear();
        model->clear();
        model->clearEditText();
        key->clear();
    });
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    Settings next;
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        next = {endpoint->text().trimmed(), model->currentText().trimmed(), key->text().trimmed().toUtf8()};
        if (!next.endpoint.isEmpty() || !next.model.isEmpty() || !next.token.isEmpty()) {
            const auto error = next.error();
            if (!error.isEmpty()) return warning->setText(error);
        }
        dialog.accept();
    });
    dialog.resize(UiScale::windowSize(&dialog, {540, dialog.sizeHint().height()}));
    if (dialog.exec() != QDialog::Accepted) return false;
    profile().save(next);
    return true;
}

void ChatModel::send(const QJsonArray &messages)
{
    cancel();
    const auto &s = profile().value;
    const auto error = s.error();
    if (!error.isEmpty()) return emit failed(error);
    const QUrl url(s.endpoint, QUrl::StrictMode);
    const auto body = QJsonDocument(QJsonObject{{"model", s.model}, {"messages", messages},
                                                 {"stream", false}}).toJson(QJsonDocument::Compact);
    if (body.size() > maxRequestBytes)
        return emit failed(bilingual("Message history exceeds 512 KiB. Start a new chat or shorten the input.",
                                     "请求超过 512 KiB，请新建对话或缩短输入。"));

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    if (!s.token.isEmpty()) request.setRawHeader("Authorization", "Bearer " + s.token);
    if (!network) network = new QNetworkAccessManager(this);
    network->setProxy(QNetworkProxy(loopback(url) ? QNetworkProxy::NoProxy : QNetworkProxy::DefaultProxy));
    reply = network->post(request, body);
    reply->setReadBufferSize(64 * 1024);
    connect(reply, &QNetworkReply::readyRead, this, &ChatModel::receive);
    connect(reply, &QNetworkReply::finished, this, &ChatModel::finish);
    auto *timeout = new QTimer(reply);
    timeout->setObjectName("chatRequestTimeout");
    timeout->setSingleShot(true);
    connect(timeout, &QTimer::timeout, this, [this, pending = reply] {
        if (reply != pending) return;
        cancel();
        emit failed(bilingual("Model request timed out. Please retry.", "模型请求超时，请重试。"));
    });
    timeout->start(120000);
}

void ChatModel::cancel()
{
    if (!reply) return;
    reply->disconnect(this);
    if (reply->isRunning()) reply->abort();
    reply->deleteLater();
    reply = nullptr;
    response.clear();
}

bool ChatModel::receive()
{
    response += reply->readAll();
    if (response.size() <= maxReplyBytes) return true;
    cancel();
    emit failed(bilingual("Model response exceeds 2 MiB.", "模型回复超过 2 MiB。"));
    return false;
}

void ChatModel::finish()
{
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool ok = status == 200 && reply->error() == QNetworkReply::NoError;
    if (!ok) {
        cancel();
        // Error bodies can echo user messages, headers or key fragments.
        return emit failed(status
            ? bilingual("Model request failed (HTTP %1).", "模型请求失败（HTTP %1）。").arg(status)
            : bilingual("Cannot reach the model. Check the endpoint and connection.",
                        "无法连接模型，请检查接口地址和网络。"));
    }
    if (!receive()) return;
    const auto choices = QJsonDocument::fromJson(response).object().value("choices").toArray();
    const auto choice = choices.at(0).toObject();
    auto text = choice.value("message").toObject().value("content").toString();
    const auto reason = choice.value("finish_reason").toString();
    cancel();
    if (text.trimmed().isEmpty() || (!reason.isEmpty() && reason != "stop"))
        return emit failed(bilingual("Incomplete model response. Check the model and its Chat Completions endpoint.",
                                     "模型回复为空或不完整，请检查模型与 Chat Completions 接口。"));
    // A proxy or service can reflect headers in an otherwise valid completion.
    // Redact before the panel can display or reuse that completion as history.
    const auto &key = profile().value.token;
    if (!key.isEmpty()) text.replace(QString::fromLatin1(key), QStringLiteral("•••"));
    emit succeeded(text);
}
} // namespace chatfcn

#include "ChatModel.moc"
