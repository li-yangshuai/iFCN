#include "PreferencesDialog.h"
#include "ui/UiScale.h"
#include <QAction>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

QAction *PreferencesDialog::addToEditMenu(QWidget *editor, QMenu *edit, const QList<QAction *> &panels)
{
    if (!edit->isEmpty())
        edit->addSeparator();
    auto *action = new QAction(tr("Preferences…"), editor);
    action->setObjectName("preferences");
    action->setMenuRole(QAction::NoRole);
    if (!panels.isEmpty())
        action->setToolTip(tr("Change the theme, language, interface zoom and visible panels"));
    // A window shortcut stays available when the shared tab bar has focus.
    // The stacked widget hides all pages except the one supplying the menus.
    action->setShortcutContext(Qt::WindowShortcut);
    action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    editor->addAction(action);
    edit->addAction(action);
    connect(action, &QAction::triggered, editor, [editor, panels] {
        PreferencesDialog(editor, panels).exec();
    });
    return action;
}

void PreferencesDialog::installShortcut(QWidget *window)
{
    // These windows have no Edit menu and cannot use the underlying tab's shortcut.
    auto *shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma), window);
    connect(shortcut, &QShortcut::activated, window, [window] { PreferencesDialog(window).exec(); });
}

QAction *PreferencesDialog::addInspector(QMenu *view, QWidget *panel, const QString &name)
{
    auto *action = view->addAction(tr("Design Inspector"));
    action->setObjectName("panel_" + name);
    action->setData(name);
    action->setProperty("defaultVisible", true);
    action->setProperty("panel", QVariant::fromValue(panel));
    action->setCheckable(true);
    action->setChecked(UiScale::settings().value("panels/" + name, true).toBool());
    panel->setVisible(action->isChecked());
    connect(action, &QAction::toggled, panel, &QWidget::setVisible);
    // Resizing can toggle the action. Only explicit user choices should persist.
    connect(action, &QAction::triggered, panel, [action, panel, name](bool visible) {
        panel->setProperty("autoFolded", false);
        UiScale::settings().setValue("panels/" + name, visible);
        for (auto *other : panel->window()->findChildren<QAction *>(action->objectName()))
            if (other != action)
                fitInspector(other, !other->property("compact").toBool());
    });
    return action;
}

void PreferencesDialog::fitInspector(QAction *action, bool hasRoom)
{
    const bool wanted = UiScale::settings().value("panels/" + action->data().toString(), true).toBool();
    action->setProperty("compact", !hasRoom);
    action->property("panel").value<QWidget *>()->setProperty("autoFolded", wanted && !hasRoom);
    action->setChecked(wanted && hasRoom);
}

PreferencesDialog::PreferencesDialog(QWidget *editor, const QList<QAction *> &panels)
    : QDialog(editor)
{
    setObjectName("preferencesDialog");
    setWindowTitle(tr("Preferences"));
    auto *layout = new QVBoxLayout(this);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *body = new QWidget;
    auto *stack = new QVBoxLayout(body);
    stack->setContentsMargins(0, 0, 0, 0);
    auto *appearance = new QGroupBox(tr("Appearance"));
    auto *form = new QFormLayout(appearance);
    auto *theme = new QComboBox;
    theme->setObjectName("colorTheme");
    theme->setToolTip(tr("Change the interface colors while keeping the layout canvas white."));
    theme->addItem(QStringLiteral("One Monokai"), "dark");
    theme->addItem(tr("Light"), "light");
    theme->addItem(tr("System"), "system");
    theme->setCurrentIndex(qMax(0, theme->findData(UiScale::theme())));
    form->addRow(tr("Color theme"), theme);

    auto *slider = new QSlider(Qt::Horizontal);
    slider->setObjectName("interfaceScale");
    slider->setAccessibleName(tr("Window zoom"));
    slider->setToolTip(tr("Resize text, icons and controls independently of the layout."));
    slider->setRange(7, 15);
    slider->setPageStep(1);
    slider->setValue(UiScale::percent() / 10);
    auto *percent = new QLabel;
    const auto format = [percent](int value) { percent->setText(QString::number(value * 10) + "%"); };
    connect(slider, &QSlider::valueChanged, this, format);
    format(slider->value());
    auto *row = new QHBoxLayout;
    row->addWidget(slider, 1);
    row->addWidget(percent);
    auto *reset = new QPushButton(tr("Reset Zoom"));
    reset->setToolTip(tr("Reset interface zoom to 100%"));
    connect(reset, &QPushButton::clicked, this, [slider] { slider->setValue(10); });
    row->addWidget(reset);
    form->addRow(tr("Window zoom"), row);
    form->addRow(tr("Font"), new QLabel(QFontInfo(UiScale::uiFont()).family()));
    auto *librarySize = new QSpinBox;
    librarySize->setObjectName("libraryFontSize");
    librarySize->setRange(UiScale::defaultLibraryFontSize, UiScale::maxLibraryFontSize);
    librarySize->setSuffix(QStringLiteral(" px"));
    librarySize->setValue(UiScale::libraryFontSize());
    librarySize->setToolTip(tr("Text in the QCA and MolFCN Tiles panels at 100% window zoom."));
    form->addRow(tr("Tile library font size"), librarySize);
    auto *language = new QComboBox;
    language->setObjectName("interfaceLanguage");
    language->addItem("English", "en");
    language->addItem(QStringLiteral("简体中文"), "zh_CN");
    language->setCurrentIndex(qMax(0, language->findData(UiScale::language())));
    form->addRow(tr("Language"), language);
    stack->addWidget(appearance);

    auto *group = new QGroupBox(tr("Toolbars and panels"));
    auto *grid = new QGridLayout(group);
    QList<QCheckBox *> checks;
    for (auto *action : panels) {
        auto *box = new QCheckBox(action->text());
        if (action->toolTip() != action->text()) box->setToolTip(action->toolTip());
        box->setObjectName("show_" + action->data().toString());
        const auto *panel = action->property("panel").value<QWidget *>();
        box->setChecked(action->isChecked() || panel->property("autoFolded").toBool());
        grid->addWidget(box, checks.size() / 2, checks.size() % 2);
        checks.append(box);
    }
    auto *panelHint = new QLabel(tr("Panels open automatically when relevant and space permits."));
    panelHint->setWordWrap(true);
    panelHint->setObjectName("preferenceHint");
    grid->addWidget(panelHint, (checks.size() + 1) / 2, 0, 1, 2);
    group->setVisible(!panels.isEmpty());
    stack->addWidget(group);

    auto *window = new QGroupBox(UiScale::bilingual("Window behavior", "窗口行为"));
    auto *windowLayout = new QVBoxLayout(window);
    auto *closeToTray = new QCheckBox(UiScale::bilingual(
        "Keep iFCN in the system tray when the main window closes", "关闭主窗口后，iFCN 继续在系统托盘中运行"));
    closeToTray->setObjectName("closeToTray");
    closeToTray->setChecked(UiScale::settings().value("general/closeToTray", true).toBool());
    closeToTray->setToolTip(UiScale::bilingual(
        "Without a system tray, closing the main window exits iFCN as usual.",
        "如果系统托盘不可用，关闭主窗口将照常退出 iFCN。"));
    windowLayout->addWidget(closeToTray);
    stack->addWidget(window);

    auto *updates = new QGroupBox(tr("Updates"));
    auto *updateLayout = new QVBoxLayout(updates);
    auto *automatic = new QCheckBox(tr("Check GitHub for updates at startup"));
    automatic->setObjectName("automaticUpdates");
    automatic->setChecked(UiScale::settings().value("updates/automatic", true).toBool());
    automatic->setToolTip(tr("Check once a day for a new stable release. Downloads require your approval."));
    updateLayout->addWidget(automatic);
    stack->addWidget(updates);
    stack->addStretch();
    scroll->setWidget(body);
    layout->addWidget(scroll);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::RestoreDefaults | QDialogButtonBox::Ok |
                                          QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
    buttons->button(QDialogButtonBox::RestoreDefaults)->setToolTip(UiScale::bilingual(
        "Restore the default preferences and panel layout when you apply.",
        "点击应用后，偏好设置和面板布局将恢复为默认值。"));
    buttons->button(QDialogButtonBox::Apply)->setToolTip(tr("Save changes and keep Preferences open."));
    layout->addWidget(buttons);
    auto apply = [=] {
        UiScale::settings().setValue("general/closeToTray", closeToTray->isChecked());
        UiScale::settings().setValue("updates/automatic", automatic->isChecked());
        UiScale::setLanguage(language->currentData().toString());
        UiScale::setAppearance(theme->currentData().toString(), slider->value() * 10, librarySize->value());
        if (buttons->property("restoreWorkspace").toBool()) {
            if (auto *reset = editor->findChild<QAction *>("resetWorkspace")) reset->trigger();
            buttons->setProperty("restoreWorkspace", false);
        }
        for (int i = 0; i < panels.size(); ++i) {
            auto *action = panels.at(i);
            const bool show = checks.at(i)->isChecked();
            const auto *panel = action->property("panel").value<QWidget *>();
            const bool requested = action->isChecked() || panel->property("autoFolded").toBool();
            if (requested == show) continue;
            // A folded pane is already unchecked in the activity bar. Unchecking
            // it in Preferences should also cancel its automatic restoration.
            {
                QSignalBlocker block(action);
                action->setChecked(!show);
            }
            action->trigger();
        }
        UiScale::settings().sync();
    };
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, apply);
    connect(buttons, &QDialogButtonBox::accepted, this, [this, apply] { apply(); accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, [=] {
        buttons->setProperty("restoreWorkspace", true);
        slider->setValue(10);
        librarySize->setValue(UiScale::defaultLibraryFontSize);
        theme->setCurrentIndex(0);
        language->setCurrentIndex(0);
        closeToTray->setChecked(true);
        automatic->setChecked(true);
        for (int i = 0; i < checks.size(); ++i)
            checks.at(i)->setChecked(panels.at(i)->property("defaultVisible").toBool());
    });
    // Follow the workspace when a large saved zoom is opened on a small
    // screen. A dialog remains scrollable even below its preferred height.
    const auto fitDialog = [this, editor, body, buttons, layout, scroll, group] {
        const auto available = UiScale::windowSize(this, QSize(2400, 1600));
        const int scale = UiScale::workspacePercent(available.boundedTo(editor->window()->size()));
        setFont(UiScale::uiFont(scale));
        setStyleSheet(scale == UiScale::percent() ? QString() : UiScale::style(
            "QWidget { font-size: @uiFont; }"
            "QCheckBox::indicator { width: 12px; height: 12px; }"
            "QComboBox, QPushButton { min-height: 18px; padding: 2px 6px; }"
            "QComboBox::drop-down { width: 18px; }", scale));
        // Use spare height before introducing a scrollbar on short displays.
        const auto margins = layout->contentsMargins();
        const int content = body->sizeHint().height() + 2 * scroll->frameWidth()
                          + buttons->sizeHint().height() + layout->spacing() + margins.top() + margins.bottom();
        const int height = qMax(UiScale::px(group->isHidden() ? 320 : 476, scale), content);
        resize(QSize(UiScale::px(520, scale), height).boundedTo(available));
    };
    UiScale::onChanged(this, fitDialog);
    UiScale::onLanguageChanged(this, fitDialog);
}
