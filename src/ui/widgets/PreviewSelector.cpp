#include "PreviewSelector.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/WorkbenchIcons.h"
#include <QActionGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QToolButton>

PreviewSelector::PreviewSelector(QWidget *slot, QMenu *viewMenu) : QWidget(slot)
{
    constexpr auto t = UiScale::bilingual;
    setObjectName("previewSelector");
    setAttribute(Qt::WA_StyledBackground);
    hide(); // The tab host will reserve space before showing these controls.
    auto *menu = viewMenu->addMenu(t("Preview", "预览"));
    menu->setObjectName("previewMenu");
    group = new QActionGroup(menu);
    choices = new QWidget(this);
    auto *row = new QHBoxLayout(choices);
    row->setContentsMargins(5, 0, 5, 0);
    row->setSpacing(2);
    row->addWidget(new QLabel(menu->title()));

    const auto add = [&](PreviewMode mode, const char *name, const QString &label,
                         const QString &tip, const char *icon) {
        auto *action = menu->addAction(label);
        group->addAction(action);
        action->setCheckable(true);
        action->setChecked(mode == PreviewMode::Auto);
        action->setToolTip(tip);
        WorkbenchIcons::line(action, icon);
        connect(action, &QAction::triggered, this, [this, mode] { emit modeSelected(mode); });
        auto *button = new QToolButton;
        button->setObjectName(name);
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        row->addWidget(button);
    };
    add(PreviewMode::Auto, "previewAuto", t("Auto", "自动"),
        t("Scroll over the canvas to switch between cells and logic gates.",
          "在画布上滚动鼠标滚轮，随缩放自动切换元胞和逻辑门。"),
        "M3 10a7 7 0 1 0 14 0a7 7 0 1 0-14 0M15 15l6 6M7 10h6M10 7v6");
    add(PreviewMode::Cells, "previewCells", t("Cells", "元胞"),
        t("Keep individual cells visible while zooming.", "缩放时保持元胞预览。"),
        "M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z");
    add(PreviewMode::Gates, "previewGates", t("Gates", "逻辑门"),
        t("Keep recognized gates in view while zooming. Other cells stay visible.",
          "缩放时保持逻辑门预览，未识别的部分保留元胞。"),
        "M6 5h6a7 7 0 0 1 0 14H6zM1 9h5M1 15h5M19 12h4");

    compact = new QToolButton(this);
    compact->setObjectName("previewCompact");
    compact->setPopupMode(QToolButton::InstantPopup);
    compact->setMenu(menu);
    const auto refresh = [this, menu] {
        auto *action = group->checkedAction();
        compact->setIcon(action->icon());
        compact->setToolTip(menu->title() + " · " + action->text());
        compact->setAccessibleName(compact->toolTip());
    };
    connect(group, &QActionGroup::triggered, this, refresh);
    UiScale::onChanged(this, refresh);
    UiScale::onLanguageChanged(this, refresh);
}

void PreviewSelector::setGatesOnly(bool enabled)
{
    if (enabled == (previousMode != nullptr)) return;
    auto *gates = group->actions().last();
    if (enabled) {
        previousMode = group->checkedAction();
        gates->setChecked(true);
    } else {
        previousMode->setChecked(true);
        previousMode = nullptr;
    }
    group->setEnabled(!enabled);
    compact->setEnabled(!enabled);
    compact->setIcon(group->checkedAction()->icon());
    compact->setToolTip(compact->menu()->title() + " · " + group->checkedAction()->text());
    compact->setAccessibleName(compact->toolTip());
}

int PreviewSelector::fitToTabRow(int height, const QFont &text)
{
    const int available = parentWidget()->width();
    const int side = qBound(12, height - 9, 18);
    if (compact->iconSize().width() != side) {
        for (auto *button : findChildren<QToolButton *>())
            button->setIconSize({side, side});
    }
    if (font() != text) setFont(text);
    // Retain space for the active document and the tab scrolling arrows.
    const int full = choices->sizeHint().width();
    const bool narrow = available - full < 6 * height;
    const int width = narrow ? compact->sizeHint().width() + 6 : full;
    if (available < width + 2 * height) {
        hide();
        return 0;
    }
    setGeometry(available - width, 0, width, height);
    choices->setVisible(!narrow);
    compact->setVisible(narrow);
    if (narrow) compact->setGeometry(rect().adjusted(3, 1, -3, -1));
    else choices->setGeometry(rect());
    show();
    return width;
}
