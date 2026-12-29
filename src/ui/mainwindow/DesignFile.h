#ifndef IFCN_DESIGNFILE_H
#define IFCN_DESIGNFILE_H

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QMimeData>
#include <QTextCodec>
#include <QUrl>
#include <optional>

namespace DesignFile {
void remember(const QString &path);
QStringList recentDesigns();
QString chooseDesign(QWidget *parent);
bool confirmReplacement(QWidget *parent, const QString &path);
QByteArray fileDigest(const QString &path);
bool confirmSave(QWidget *parent, const QString &path, const QByteArray &lastDigest);

inline bool isMolecular(const QString &path)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == "qll" || suffix == "molfcn" || path.endsWith(".qll.gz", Qt::CaseInsensitive);
}

inline bool isVerilog(const QString &fileName)
{
    const auto suffix = QFileInfo(fileName).suffix().toLower();
    return suffix == QStringLiteral("v") || suffix == QStringLiteral("sv");
}

inline QString firstSupportedDrop(const QMimeData *mimeData)
{
    if (!mimeData || !mimeData->hasUrls()) {
        return {};
    }
    const auto urls = mimeData->urls();
    for (const QUrl &url : urls) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QString path = url.toLocalFile();
        const QFileInfo info(path);
        const QString suffix = info.suffix().toLower();
        if ((suffix == QStringLiteral("ifcn") || suffix == QStringLiteral("qca") || isVerilog(path) || isMolecular(path))
            && info.isFile()) {
            return path;
        }
    }
    return {};
}

inline std::optional<QString> readVerilog(QWidget *parent, const QString &fileName)
{
    const auto fail = [parent](const QString &message) -> std::optional<QString> {
        if (qEnvironmentVariableIntValue("IFCN_NONINTERACTIVE") != 0) {
            qWarning().noquote() << message;
        } else {
            QMessageBox::warning(parent, QObject::tr("Open Verilog"), message);
        }
        return std::nullopt;
    };
    const QString path = QDir::toNativeSeparators(fileName);
    if (!QFileInfo(fileName).isFile()) {
        return fail(QObject::tr("Cannot open Verilog file %1").arg(path));
    }
    QFile file(fileName);
    const bool opened = file.open(QIODevice::ReadOnly | QIODevice::Text);
    const QByteArray data = opened ? file.readAll() : QByteArray();
    if (!opened || file.error() != QFileDevice::NoError) {
        return fail(QObject::tr("Cannot read %1\n%2").arg(path, file.errorString()));
    }
    // A lossy decode can replace bytes in identifiers and corrupt a later save.
    QTextCodec::ConverterState state;
    const QString source = QTextCodec::codecForName("UTF-8")->toUnicode(data.constData(), data.size(), &state);
    if (data.contains('\0') || state.invalidChars || state.remainingChars) {
        return fail(QObject::tr("Expected a UTF-8 Verilog text file.\n%1").arg(path));
    }
    if (source.trimmed().isEmpty()) {
        return fail(QObject::tr("The Verilog file is empty.\n%1").arg(path));
    }
    return source;
}
} // namespace DesignFile

#endif
