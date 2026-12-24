#include "ui/UiScale.h"
#include <QApplication>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QRegularExpression>
#include <QScreen>
#include <QShortcut>
#include <QSettings>
#include <QWindow>
#include <QWidget>
#include <QFontInfo>

namespace UiScale {
void initializeLanguage();
namespace {
QSize availableWindowSize(QWidget *widget)
{
    auto *handle = widget ? widget->window()->windowHandle() : nullptr;
    if (!handle && widget && widget->parentWidget()) handle = widget->parentWidget()->window()->windowHandle();
    const auto *screen = handle ? handle->screen() : qApp->primaryScreen();
    return screen->availableGeometry().size() - QSize(28, 56);
}

class Appearance : public QObject {
    Q_OBJECT
public:
    int zoom = 100;
    int libraryPixels = defaultLibraryFontSize;
    QString scheme = "light";
    bool systemDark = false;
    QString sheet;
    QPalette defaults;
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // Qt can restore a file picker sized for a larger monitor. This
        // applies to exports from standalone waveform windows as well.
        if (event->type() == QEvent::Show) {
            if (auto *dialog = qobject_cast<QFileDialog *>(watched)) {
                const auto size = dialog->size().boundedTo(availableWindowSize(dialog));
                if (size != dialog->size()) dialog->resize(size);
            }
        }
        return false;
    }
signals:
    void changed();
};

Appearance &state()
{
    static Appearance value;
    return value;
}

QFont interfaceFont()
{
    auto result = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    if (result.styleHint() == QFont::Serif || QFontInfo(result).fixedPitch())
        result = QFont("sans-serif");
    // Keep the same Latin face for both languages. Qt resolves Chinese
    // glyphs through the platform's UI font before its general fallback.
#ifdef Q_OS_WIN
    result = QFont("Segoe UI");
    result.setFamilies({"Segoe UI", "Microsoft YaHei UI", "Microsoft YaHei"});
#elif defined(Q_OS_MACOS)
    result.setFamilies({result.family(), "PingFang SC"});
#else
    result.setFamilies({result.family(), "Noto Sans CJK SC", "WenQuanYi Micro Hei"});
#endif
    result.setStyleHint(QFont::SansSerif);
    result.setWeight(QFont::Normal);
    return result;
}

int uiFontPixels(int scale)
{
    // Qt scales logical pixels for the display. Only apply the user's zoom here.
    return qMax(12, px(13, scale));
}

QFont editorFont()
{
    auto result = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    if (QFontDatabase().hasFamily("Consolas")) result = QFont("Consolas");
#endif
    // Some Qt platform plugins return the general UI font for FixedFont.
    if (!QFontInfo(result).fixedPitch()) result = QFont("monospace");
    // Qt 5 resolves family and families independently. Inheriting the UI's
    // fallback list can make a generic "monospace" request render as sans.
    result.setFamilies({result.family()});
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
    // Desktop DPI scaling is already applied, even on large monitors.
    const int w = available.width(), h = available.height();
    if (w < 760 || h < 500) return 80;
    if (w < 1200 || h < 670) return 90;
    return 100;
}

void initialize()
{
    auto &s = state();
    qApp->installEventFilter(&s);
    s.defaults = qApp->palette();
    s.systemDark = s.defaults.color(QPalette::Window).lightness() < 128;
    QFile sheet(":/interface.qss");
    if (sheet.open(QIODevice::ReadOnly)) s.sheet = QString::fromUtf8(sheet.readAll());
    initializeLanguage();
    const auto available = qApp->primaryScreen()->availableGeometry().size();
    s.zoom = qBound(70, settings().value("appearance/zoom", defaultPercent(available)).toInt(), 150);
    // 0.12.2 saved its 11 px default even when only the window zoom changed.
    // Follow the new default, but keep a later explicit choice of 11 px.
    const int oldDefault = settings().value("appearance/libraryFontDefault", 11).toInt();
    const int saved = settings().value("appearance/libraryFontSize", oldDefault).toInt();
    s.libraryPixels = saved == oldDefault ? defaultLibraryFontSize
                                         : qBound(defaultLibraryFontSize, saved, maxLibraryFontSize);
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
    static const auto base = interfaceFont();
    QFont result = base;
    result.setPixelSize(uiFontPixels(scale));
    return result;
}

QFont workspaceFont(int scale)
{
    auto result = uiFont(scale);
    // Keep menus and panels compact even when a narrow window caps the zoom.
    result.setPixelSize(qMax(11, result.pixelSize() - 2));
    return result;
}

QFont statusFont(int scale)
{
    auto result = uiFont(scale);
    result.setPixelSize(qMax(12, result.pixelSize() - 1));
    return result;
}

int libraryFontSize() { return state().libraryPixels; }

QFont libraryFont(int scale)
{
    auto result = uiFont(scale);
    // Keep the chosen size readable when a small window caps the UI zoom.
    result.setPixelSize(px(libraryFontSize(), qMax(scale, 100)));
    return result;
}

QFont codeFont(int pointSize, int scale)
{
    static const QFont base = editorFont();
    return scaledFont(base, pointSize, scale);
}

QSize windowSize(QWidget *widget, QSize base)
{
    return QSize(px(base.width()), px(base.height())).boundedTo(
        availableWindowSize(widget));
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
            if (!part.captured(1).isEmpty()) value = qMax(12, value);
            if (part.captured(2) == "1") value = 1;
            result += part.captured(1) + QString::number(value) + "px";
        }
        from = part.capturedEnd();
    }
    result += css.mid(from);
    if (result.contains('@')) {
        const bool dark = isDark();
        result.replace("@uiFont", QString::number(uiFontPixels(scale)) + "px")
              .replace("@accent", dark ? "#679cff" : "#1972cb")
              .replace("@primaryHover", dark ? "#436fc5" : "#105ca9")
              .replace("@primary", dark ? "#3464b9" : "#156bc1")
              .replace("@activeInk", dark ? "#92c4ff" : "#105ca9")
              .replace("@activeFill", dark ? "#293f5a" : "#e6f1fe")
              .replace("@activeLine", dark ? "#416c99" : "#aecff4")
              .replace("@panel", dark ? "#232730" : "#f6f8fb")
              .replace("@line", dark ? "#373e49" : "#dbe2eb")
              .replace("@tabs", dark ? "#1d1f23" : "#edf1f6")
              .replace("@tabActive", dark ? "#383e4a" : "#ffffff")
              .replace("@tabInactive", dark ? "#21252b" : "#eff1f4")
              .replace("@input", dark ? "#1d1f23" : "#ffffff")
              .replace("@statusHover", dark ? "#383e4a" : "#e5edf6")
              .replace("@statusText", dark ? "#c2c8d2" : "#41556d")
              .replace("@statusBadge", dark ? "#98c379" : "#08765c")
              .replace("@statusError", dark ? "#ff818c" : "#ba3240")
              .replace("@statusRunning", dark ? "#e5c07b" : "#1269ad")
              .replace("@status", dark ? "#21252b" : "#f6f8fb");
    }
    return result;
}

void setAppearance(const QString &themeName, int zoom, int libraryPixels)
{
    auto &s = state();
    zoom = qBound(70, zoom, 150);
    libraryPixels = qBound(defaultLibraryFontSize, libraryPixels, maxLibraryFontSize);
    // Applying the suggested zoom is still an explicit choice. Save it even
    // if this screen's first-run default happens to be the same value.
    settings().setValue("appearance/zoom", zoom);
    settings().setValue("appearance/theme", themeName);
    settings().setValue("appearance/libraryFontDefault", defaultLibraryFontSize);
    settings().setValue("appearance/libraryFontSize", libraryPixels);
    const bool libraryChanged = s.libraryPixels != libraryPixels;
    s.libraryPixels = libraryPixels;
    if (s.zoom == zoom && s.scheme == themeName) {
        if (libraryChanged) emit s.changed();
        return;
    }
    s.zoom = zoom;
    s.scheme = themeName;
    apply();
}

void setPercent(int zoom) { setAppearance(theme(), zoom); }
}

#include "UiScale.moc"
