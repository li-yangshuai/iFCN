#pragma once

class QAction;
class QPixmap;
class QString;
namespace WorkbenchIcons {
QPixmap drawing(const QString &svg, int size);
void files(QAction *create, QAction *open, QAction *save);
void line(QAction *action, const char *path);
}
