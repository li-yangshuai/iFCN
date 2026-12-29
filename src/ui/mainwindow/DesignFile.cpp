#include "DesignFile.h"
#include "ui/UiScale.h"
#include <QCryptographicHash>
#include <QFileDialog>
#include <QSettings>

namespace DesignFile
{
namespace
{
const QString recentKey = QStringLiteral("recent/designs");
bool canOpen(const QFileInfo &file)
{
    const auto suffix = file.suffix().toLower();
    return (suffix == "ifcn" || suffix == "qca" || isVerilog(file.fileName()) ||
            isMolecular(file.fileName())) &&
           !file.filePath().startsWith(":/") && file.isFile() && file.isReadable();
}
} // namespace

// Only needed when the application appends a suffix after the file dialog
// has already checked the name the user typed.
bool confirmReplacement(QWidget *parent, const QString &path)
{
    return !QFileInfo::exists(path) ||
        QMessageBox::question(parent, QObject::tr("Save As"),
                              QObject::tr("Replace the existing file %1?").arg(QDir::toNativeSeparators(path)),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

QByteArray fileDigest(const QString &path)
{
    QFile file(path);
    QCryptographicHash digest(QCryptographicHash::Sha256);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly) || !digest.addData(&file))
        return {};
    return digest.result();
}

bool confirmSave(QWidget *parent, const QString &path, const QByteArray &lastDigest)
{
    // A second tab or another program can save within the same timestamp
    // resolution, even without changing the file size.
    if (!QFileInfo::exists(path) || (!lastDigest.isEmpty() && fileDigest(path) == lastDigest))
        return true;
    return QMessageBox::warning(parent, QObject::tr("File changed"),
        QObject::tr("%1 has changed on disk. Replace it with this tab's version?\n"
                    "Choose No to keep both versions and use Save As for your edits.")
            .arg(QDir::toNativeSeparators(path)),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

QStringList recentDesigns()
{
    QStringList result;
    for (const auto &path : UiScale::settings().value(recentKey).toStringList())
        if (canOpen(QFileInfo(path)) && !result.contains(path))
            result.append(path);
    return result;
}

void remember(const QString &path)
{
    const QFileInfo file(path);
    if (!canOpen(file))
        return;
    auto paths = UiScale::settings().value(recentKey).toStringList();
    paths.removeAll(file.absoluteFilePath());
    paths.prepend(file.absoluteFilePath());
    UiScale::settings().setValue(recentKey, QStringList(paths.mid(0, 12)));
}

QString chooseDesign(QWidget *parent)
{
    return QFileDialog::getOpenFileName(
        parent, QObject::tr("Open Design"), QDir::currentPath(),
        QObject::tr("Design files (*.ifcn *.qca *.molfcn *.qll *.qll.gz *.v *.sv);;Molecular designs (*.molfcn "
                    "*.qll *.qll.gz);;Verilog source (*.v *.sv);;Layouts (*.ifcn *.qca);;All files (*)"));
}
} // namespace DesignFile
