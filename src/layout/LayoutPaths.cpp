#include "LayoutPaths.h"

#include <QCoreApplication>
#include <QStandardPaths>

QDir layoutOutputBase(const QFileInfo &source)
{
    const auto sourceDir = source.absoluteDir();
    const auto sourcePath = sourceDir.canonicalPath();
    if (sourcePath.isEmpty()) return QDir::current();

    // Preserve suite subdirectories so TOY/xor2 and MAJ/xor2 cannot collide.
    const auto suitePath = [&](const QDir &base) {
        const auto root = QDir(base.filePath("benchmarks")).canonicalPath();
        if (root.isEmpty()) return QString();
        const auto relative = QDir(root).relativeFilePath(sourcePath);
        if (QDir::isAbsolutePath(relative) || relative == ".." || relative.startsWith("../"))
            return QString();
        return relative;
    };
    const auto suite = suitePath(QDir(QStringLiteral(IFCN_PROJECT_SOURCE_DIR)));
    if (!suite.isEmpty())
        return QDir(QStringLiteral(IFCN_PROJECT_BINARY_DIR "/runs/") + suite);

    const auto binary = QDir(QCoreApplication::applicationDirPath());
#ifdef Q_OS_MACOS
    const auto bundled = suitePath(QDir(binary.filePath("../Resources")));
#else
    const auto bundled = suitePath(QDir(binary.filePath("..")));
#endif
    if (!bundled.isEmpty()) {
        const auto data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        return QDir(data + "/runs/" + bundled);
    }
    return sourceDir;
}
