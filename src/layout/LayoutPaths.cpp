#include "LayoutPaths.h"

#include <QCoreApplication>
#include <QCryptographicHash>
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

bool ensureLayoutDirectory(QDir &directory, const QFileInfo &source)
{
    const auto ensureWritable = [](const QDir &dir) {
        return dir.mkpath(".") && QFileInfo(dir.absolutePath()).isWritable();
    };
    if (ensureWritable(directory)) return true;

    // Never hide a name collision with a file or a broken link. A read-only
    // project or working directory can still supply a valid layout input.
    const QFileInfo target(directory.absolutePath());
    if ((target.exists() && !target.isDir()) || target.isSymLink()) return false;
    const auto data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (data.isEmpty()) return false;
    const auto path = source.filePath().isEmpty() ? QDir::currentPath() : source.absoluteFilePath();
    const auto id = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
    directory = QDir(data + "/runs/" + QString::fromLatin1(id) + "/" + directory.dirName());
    return ensureWritable(directory);
}
