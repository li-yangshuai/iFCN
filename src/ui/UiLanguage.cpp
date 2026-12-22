#include "ui/UiScale.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QGroupBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTableWidget>
#include <QToolBox>
#include <QTranslator>
#include <atomic>

namespace UiScale {
namespace {
class Catalog final : public QTranslator {
    Q_OBJECT
public:
    explicit Catalog(QObject *parent) : QTranslator(parent), chinese(UiScale::language() == "zh_CN")
    {
        for (const auto *name : {"desktop", "editor", "dialogs", "layout", "waveform", "molecular"}) {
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
        const auto entry = strings.constFind(QString::fromUtf8(source));
        if (entry == strings.cend()) return {};
        return chinese ? entry.value() : entry.key();
    }

    QString bilingual(const char *english, const char *translation)
    {
        const auto pair = inlineTexts.insert({QString::fromUtf8(english), QString::fromUtf8(translation)});
        return chinese ? pair->second : pair->first;
    }

    void switchTo(bool useChinese);

signals:
    void languageChanged();

private:
    std::atomic_bool chinese;
    QHash<QString, QString> strings;
    QSet<QPair<QString, QString>> inlineTexts;
};

QPointer<Catalog> catalog;

// These hand-built widgets retain implicitly shared copies of static tr() strings.
// Match only the catalog's own storage. A filename equal to "Start" must stay
// untouched, and "Start" and "Start Page" both translate to the same Chinese text.
// Views with formatted or elided text regenerate it via onLanguageChanged().
class Retranslate {
public:
    void add(const QString &before, const QString &after)
    {
        if (!before.isEmpty() && before != after) translations.insert(before.constData(), after);
    }

    void property(QObject *object, const char *key) const
    {
        replace(object->property(key).toString(), [&](const QString &s) { object->setProperty(key, s); });
    }

    void action(QAction *a) const
    {
        for (auto key : {"text", "iconText", "toolTip", "statusTip", "whatsThis"}) property(a, key);
    }

    void widget(QWidget *w) const
    {
        for (auto key : {"windowTitle", "toolTip", "statusTip", "whatsThis", "accessibleName"})
            property(w, key);
        if (auto *button = qobject_cast<QAbstractButton *>(w)) {
            const auto shortcut = button->shortcut();
            property(w, "text");
            if (!shortcut.isEmpty() && button->shortcut().isEmpty()) button->setShortcut(shortcut);
        } else if (qobject_cast<QLabel *>(w)) {
            property(w, "text");
        } else if (qobject_cast<QGroupBox *>(w) || qobject_cast<QMenu *>(w)) {
            property(w, "title");
        } else if (qobject_cast<QPlainTextEdit *>(w) || qobject_cast<QLineEdit *>(w)) {
            property(w, "placeholderText");
        } else if (auto *tabs = qobject_cast<QTabBar *>(w)) {
            for (int i = 0; i < tabs->count(); ++i) {
                replace(tabs->tabText(i), [&](const QString &s) { tabs->setTabText(i, s); });
                replace(tabs->tabToolTip(i), [&](const QString &s) { tabs->setTabToolTip(i, s); });
            }
        } else if (auto *box = qobject_cast<QToolBox *>(w)) {
            for (int i = 0; i < box->count(); ++i)
                replace(box->itemText(i), [&](const QString &s) { box->setItemText(i, s); });
        } else if (auto *combo = qobject_cast<QComboBox *>(w)) {
            if (combo->isEditable()) return;
            const QSignalBlocker blocked(combo);
            for (int i = 0; i < combo->count(); ++i) {
                replace(combo->itemText(i), [&](const QString &s) { combo->setItemText(i, s); });
                replace(combo->itemData(i, Qt::ToolTipRole).toString(),
                        [&](const QString &s) { combo->setItemData(i, s, Qt::ToolTipRole); });
            }
        } else if (auto *list = qobject_cast<QListWidget *>(w)) {
            const QSignalBlocker blocked(list);
            for (int i = 0; i < list->count(); ++i) item(list->item(i));
        } else if (auto *table = qobject_cast<QTableWidget *>(w)) {
            const QSignalBlocker blocked(table);
            for (int col = 0; col < table->columnCount(); ++col) item(table->horizontalHeaderItem(col));
            for (int row = 0; row < table->rowCount(); ++row) {
                item(table->verticalHeaderItem(row));
                for (int col = 0; col < table->columnCount(); ++col) item(table->item(row, col));
            }
        }
    }

private:
    template<class Set>
    void replace(const QString &text, Set set) const
    {
        const auto it = translations.constFind(text.constData());
        if (it != translations.cend()) set(*it);
    }
    template<class Item>
    void item(Item *item) const
    {
        if (!item) return;
        replace(item->text(), [&](const QString &s) { item->setText(s); });
        replace(item->toolTip(), [&](const QString &s) { item->setToolTip(s); });
    }
    QHash<const QChar *, QString> translations;
};

void Catalog::switchTo(bool useChinese)
{
    if (chinese == useChinese) return;
    chinese = useChinese;
    Retranslate update;
    const auto add = [&](const QString &en, const QString &zh) {
        if (chinese) update.add(en, zh);
        else update.add(zh, en);
    };
    for (auto i = strings.cbegin(); i != strings.cend(); ++i) add(i.key(), i.value());
    for (const auto &pair : qAsConst(inlineTexts)) add(pair.first, pair.second);

    // The same action may appear in a menu, a toolbar and the active tab's menu bar.
    QSet<QAction *> actions;
    for (auto *w : QApplication::allWidgets())
        for (auto *a : w->actions()) actions.insert(a);
    for (auto *a : actions) update.action(a);
    for (auto *w : QApplication::allWidgets()) update.widget(w);
    QEvent change(QEvent::LanguageChange);
    QCoreApplication::sendEvent(qApp, &change);
    emit languageChanged();
}
} // namespace

void initializeLanguage()
{
    if (catalog) return;
    catalog = new Catalog(qApp);
    qApp->installTranslator(catalog);
}

QString language() { return settings().value("appearance/language", "en").toString(); }

void setLanguage(const QString &lang)
{
    if (lang != "en" && lang != "zh_CN") return;
    settings().setValue("appearance/language", lang);
    if (catalog) catalog->switchTo(lang == "zh_CN");
}

void onLanguageChanged(QObject *context, std::function<void()> apply)
{
    initializeLanguage();
    QObject::connect(catalog, &Catalog::languageChanged, context, std::move(apply));
}

QString bilingual(const char *english, const char *chinese)
{
    if (catalog) return catalog->bilingual(english, chinese);
    return QString::fromUtf8(language() == "zh_CN" ? chinese : english);
}
} // namespace UiScale

#include "UiLanguage.moc"
