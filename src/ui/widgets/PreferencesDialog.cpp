#include "PreferencesDialog.h"
#include "ui/mainwindow/MainWindow.h"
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
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QVBoxLayout>

PreferencesDialog::PreferencesDialog(MainWindow *editor, const QList<QAction *> &panels)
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
    auto *language = new QComboBox;
    language->setObjectName("interfaceLanguage");
    language->addItem("English", "en");
    language->addItem(QStringLiteral("简体中文"), "zh_CN");
    language->setCurrentIndex(qMax(0, language->findData(UiScale::language())));
    form->addRow(tr("Language"), language);
    auto *hint = new QLabel(tr("Language changes take effect after restarting iFCN."));
    hint->setObjectName("preferenceHint");
    hint->setWordWrap(true);
    form->addRow(hint);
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
    stack->addWidget(group);
    stack->addStretch();
    scroll->setWidget(body);
    layout->addWidget(scroll);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::RestoreDefaults | QDialogButtonBox::Ok |
                                          QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
    buttons->button(QDialogButtonBox::RestoreDefaults)->setToolTip(
        tr("Reset appearance, language and panel layout when you apply these settings."));
    buttons->button(QDialogButtonBox::Apply)->setToolTip(tr("Save changes and keep Preferences open."));
    layout->addWidget(buttons);
    auto apply = [=] {
        UiScale::setLanguage(language->currentData().toString());
        UiScale::setAppearance(theme->currentData().toString(), slider->value() * 10);
        if (buttons->property("restoreWorkspace").toBool()) {
            editor->findChild<QAction *>("resetWorkspace")->trigger();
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
        theme->setCurrentIndex(0);
        language->setCurrentIndex(0);
        for (int i = 0; i < checks.size(); ++i)
            checks.at(i)->setChecked(panels.at(i)->property("defaultVisible").toBool());
    });
    // Follow the workspace when a large saved zoom is opened on a small
    // screen. A dialog remains scrollable even below its preferred height.
    UiScale::onChanged(this, [this, editor, body, buttons, layout, scroll] {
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
        const int height = qMax(UiScale::px(476, scale), content);
        resize(QSize(UiScale::px(520, scale), height).boundedTo(available));
    });
}
