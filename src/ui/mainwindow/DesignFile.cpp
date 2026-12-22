#include "DesignFile.h"
#include "ui/UiScale.h"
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
