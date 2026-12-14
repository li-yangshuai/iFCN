#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

class QWidget;

namespace UpdateDialog {
struct Release {
    QString version;
    QString fileName;
    QUrl url;
    QByteArray sha256;
    qint64 size = 0;
};

enum class Status { Current, Available, Unavailable, Invalid };

Status parseRelease(const QByteArray &json, const QString &current, const QString &assetName,
                    Release &result);
bool validDownloadUrl(const QUrl &url);
void check(QWidget *parent);
}
