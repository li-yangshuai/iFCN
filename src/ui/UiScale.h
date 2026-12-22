#pragma once

#include <QColor>
#include <QFont>
#include <QSize>
#include <QString>
#include <functional>

class QObject;
class QSettings;
class QWidget;

namespace UiScale {
QSettings &settings();
void initialize();
void installZoomShortcuts(QWidget *host);
int percent();
int defaultPercent(QSize available);
void setPercent(int value);
int workspacePercent(int windowWidth);
int workspacePercent(QSize available);
int px(int value, int scale = percent());
QFont font(int pointSize, int scale = percent());
// Workbench text uses logical pixels. The same size is available as @uiFont in style().
QFont uiFont(int scale = percent());
QFont codeFont(int pointSize, int scale = percent());
QSize windowSize(QWidget *widget, QSize base);
QString style(const QString &css, int scale = percent());
void onChanged(QObject *context, std::function<void()> apply);
QString theme();
bool isDark();
QColor color(QColor original);
void setAppearance(const QString &theme, int percent);
QString language();
void setLanguage(const QString &language);
// Formatted text and custom views need to regenerate their content on a switch.
void onLanguageChanged(QObject *context, std::function<void()> apply);
QString bilingual(const char *english, const char *chinese);
}
