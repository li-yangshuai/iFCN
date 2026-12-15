#include "ui/UiScale.h"
#include <QApplication>
#include <QFile>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScreen>
#include <QShortcut>
#include <QSettings>
#include <QTranslator>
#include <QWindow>
#include <QWidget>
#include <QFontInfo>

namespace UiScale {
namespace {
class Appearance : public QObject {
    Q_OBJECT
public:
    int zoom = 100;
    QString scheme = "light";
    bool systemDark = false;
    QString sheet;
    QPalette defaults;
signals:
    void changed();
};

Appearance &state()
{
    static Appearance value;
    return value;
}

class ChineseCatalog final : public QTranslator {
public:
    explicit ChineseCatalog(QObject *parent) : QTranslator(parent)
    {
        for (const auto *name : {"desktop", "editor", "dialogs", "layout", "waveform"}) {
            QFile data(QString(":/translations/%1.json").arg(name));
            if (!data.open(QIODevice::ReadOnly)) continue;
            const auto entries = QJsonDocument::fromJson(data.readAll()).object();
            for (auto i = entries.begin(); i != entries.end(); ++i)
                strings.insert(i.key(), i.value().toString());
        }
    }
    bool isEmpty() const override { return strings.isEmpty(); }
    QString translate(const char *context, const char *source, const char *, int) const override
    {
        if (!qstrcmp(context, "QShortcut")) return {};
        return strings.value(QString::fromUtf8(source));
    }
private:
    QHash<QString, QString> strings;
};

QFont interfaceFont()
{
    auto result = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
#ifdef Q_OS_WIN
    if (QFontDatabase().hasFamily("Segoe UI")) result = QFont("Segoe UI");
#endif
    if (result.styleHint() == QFont::Serif || QFontInfo(result).fixedPitch())
        result = QFont("sans-serif");
    result.setStyleHint(QFont::SansSerif);
    return result;
}

QFont editorFont()
{
    auto result = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    if (QFontDatabase().hasFamily("Consolas")) result = QFont("Consolas");
#endif
    // Some Qt platform plugins return the general UI font for FixedFont.
    if (!QFontInfo(result).fixedPitch()) result = QFont("monospace");
    result.setStyleHint(QFont::Monospace);
    return result;
}

QFont scaledFont(QFont result, int pointSize, int scale)
{
    result.setPointSizeF(qMax(8.0, pointSize * scale / 100.0));
    return result;
}

void apply()
{
    auto &s = state();
    QPalette pal = s.defaults;
    if (isDark()) {
        pal.setColor(QPalette::Window, QColor("#21252b"));
        pal.setColor(QPalette::Base, QColor("#282c34"));
        pal.setColor(QPalette::AlternateBase, QColor("#21252b"));
        pal.setColor(QPalette::Button, QColor("#3e4451"));
        pal.setColor(QPalette::Highlight, QColor("#4b5263"));
        pal.setColor(QPalette::HighlightedText, Qt::white);
        pal.setColor(QPalette::Link, QColor("#61afef"));
        for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText}) {
            pal.setColor(role, QColor("#d7dae0"));
            pal.setColor(QPalette::Disabled, role, QColor("#7f848e"));
        }
    }
    qApp->setPalette(pal);
    qApp->setFont(uiFont());
    qApp->setStyleSheet(style(s.sheet));
    emit s.changed();
}
}

QSettings &settings()
{
    static QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "iFCN", "preferences");
    return prefs;
}

int defaultPercent(QSize available)
{
    // Qt already reports logical pixels, including any desktop DPI scaling.
    const int w = available.width(), h = available.height();
    if (w >= 2304 && h >= 1240) return 140;
    if (w >= 1850 && h >= 960) return 120;
    if (w >= 1560 && h >= 820) return 110;
    if (w < 760 || h < 500) return 80;
    if (w < 1200 || h < 670) return 90;
    return 100;
}

void initialize()
{
    auto &s = state();
    s.defaults = qApp->palette();
    s.systemDark = s.defaults.color(QPalette::Window).lightness() < 128;
    QFile sheet(":/interface.qss");
    if (sheet.open(QIODevice::ReadOnly)) s.sheet = QString::fromUtf8(sheet.readAll());
    if (language() == "zh_CN") qApp->installTranslator(new ChineseCatalog(qApp));
    const auto available = qApp->primaryScreen()->availableGeometry().size();
    s.zoom = qBound(70, settings().value("appearance/zoom", defaultPercent(available)).toInt(), 150);
    s.scheme = settings().value("appearance/theme", "dark").toString();
    apply();
}

void installZoomShortcuts(QWidget *host)
{
    const auto bind = [host](int key, int change) {
        auto *shortcut = new QShortcut(QKeySequence(Qt::CTRL | key), host);
        QObject::connect(shortcut, &QShortcut::activated, host, [change] {
            setPercent(change == 0 ? 100 : percent() + change);
        });
    };
    bind(Qt::Key_Equal, 10);
    bind(Qt::Key_Plus, 10);
    bind(Qt::Key_Minus, -10);
    bind(Qt::Key_0, 0);
}

void onChanged(QObject *context, std::function<void()> apply)
{
    QObject::connect(&state(), &Appearance::changed, context, apply);
    apply();
}

int percent() { return state().zoom; }
int workspacePercent(int windowWidth)
{
    // Taper the effective zoom toward the readable minimum on small windows.
    // Use bands so a drag does not trigger a full font/layout change per pixel.
    const int steps = qBound(0, (1240 - windowWidth) / 80, 7);
    return percent() - qRound((percent() - 70) * steps / 10.0);
}

int workspacePercent(QSize available)
{
    // A short landscape display can be very wide. Keep enough vertical space
    // for content even when a large zoom was saved on an external monitor.
    const int verticalLimit = 80 + 5 * qBound(0, (available.height() - 340) / 32, 14);
    return qMin(workspacePercent(available.width()), verticalLimit);
}

int px(int n, int scale) { return n == 0 ? 0 : qMax(1, qRound(qAbs(n) * scale / 100.0)) * (n < 0 ? -1 : 1); }
QFont font(int pointSize, int scale)
{
    static const QFont base = interfaceFont();
    return scaledFont(base, pointSize, scale);
}

QFont uiFont(int scale)
{
    return font(10, scale);
}

QFont codeFont(int pointSize, int scale)
{
    static const QFont base = editorFont();
    return scaledFont(base, pointSize, scale);
}

QSize windowSize(QWidget *widget, QSize base)
{
    auto *handle = widget ? widget->window()->windowHandle() : nullptr;
    if (!handle && widget && widget->parentWidget()) handle = widget->parentWidget()->window()->windowHandle();
    const QScreen *screen = handle ? handle->screen() : qApp->primaryScreen();
    return QSize(px(base.width()), px(base.height())).boundedTo(
        screen->availableGeometry().size() - QSize(28, 56));
}

QString theme() { return state().scheme; }
bool isDark() { return theme() == "dark" || (theme() == "system" && state().systemDark); }
QColor color(QColor c)
{
    if (!isDark() || !c.isValid()) return c;
    // Preserve selection contrast and fine borders in the One Monokai palette.
    switch (c.rgb()) {
    case 0xffd9eaff: return QColor("#4b5263");
    case 0xffdbeaff: return QColor("#3e4451");
    case 0xffdceaff: return QColor("#2c313a");
    case 0xffd7dce2: case 0xffd9dfe6: return QColor("#181a1f");
    case 0xffb9c3cf: return QColor("#454c5a");
    case 0xffaeb7c2: return QColor("#51596a");
    case 0xffe2e7ed: return QColor("#383e4a");
    case 0xff144d81: return QColor("#61afef");
    }
    const int lightness = c.lightness();
    if (c.saturation() > 120 && lightness < 200) {
        if (c.blue() > c.red() && c.blue() > c.green()) return QColor("#61afef");
        return c.lighter(170);
    }
    if (lightness >= 254) return QColor("#282c34");
    if (lightness >= 244) return QColor("#21252b");
    if (lightness >= 222) return c.saturation() > 125 ? QColor("#42557b") : QColor("#2c313a");
    if (lightness >= 169) return QColor("#434a58");
    if (lightness >= 127) return QColor("#858d9e");
    if (lightness >= 74) return QColor("#abb2bf");
    return QColor("#d7dae0");
}

QString style(const QString &css, int scale)
{
    // Always derive a fresh stylesheet from the unscaled source.
    static const QRegularExpression tokens(R"((font-size:\s*)?(-?\d+)px|#[0-9a-fA-F]{6}\b)");
    QString result;
    int from = 0;
    auto matches = tokens.globalMatch(css);
    while (matches.hasNext()) {
        const auto part = matches.next();
        result += css.mid(from, part.capturedStart() - from);
        if (part.captured(2).isEmpty()) {
            result += color(QColor(part.captured())).name();
        } else {
            int value = px(part.captured(2).toInt(), scale);
            if (!part.captured(1).isEmpty()) value = qMax(11, value);
            if (part.captured(2) == "1") value = 1;
            result += part.captured(1) + QString::number(value) + "px";
        }
        from = part.capturedEnd();
    }
    result += css.mid(from);
    if (result.contains('@')) {
        const bool dark = isDark();
        result.replace("@accent", dark ? "#528bff" : "#007acc")
              .replace("@primaryHover", dark ? "#2f6ae0" : "#007fd0")
              .replace("@primary", dark ? "#3668c6" : "#006bb1")
              .replace("@activity", dark ? "#2f333d" : "#f5f6f8")
              .replace("@tabs", dark ? "#1d1f23" : "#e9edf2")
              .replace("@tabActive", dark ? "#383e4a" : "#ffffff")
              .replace("@tabInactive", dark ? "#21252b" : "#eff1f4")
              .replace("@input", dark ? "#1d1f23" : "#ffffff")
              .replace("@statusHover", dark ? "#383e4a" : "#117abd")
              .replace("@statusText", dark ? "#c2c8d2" : "#ffffff")
              .replace("@statusBadge", dark ? "#98c379" : "#ffffff")
              .replace("@statusError", dark ? "#ff818c" : "#ffe4e4")
              .replace("@statusRunning", dark ? "#e5c07b" : "#fff1b5")
              .replace("@status", dark ? "#21252b" : "#0063a3");
    }
    return result;
}

void setAppearance(const QString &themeName, int zoom)
{
    auto &s = state();
    zoom = qBound(70, zoom, 150);
    if (s.zoom == zoom && s.scheme == themeName) return;
    s.zoom = zoom;
    s.scheme = themeName;
    settings().setValue("appearance/zoom", zoom);
    settings().setValue("appearance/theme", themeName);
    apply();
}

void setPercent(int zoom) { setAppearance(theme(), zoom); }
QString language() { return settings().value("appearance/language", "en").toString(); }
void setLanguage(const QString &lang) { settings().setValue("appearance/language", lang); }
}

#include "UiScale.moc"
