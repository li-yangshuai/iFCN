#include "QCADScene.h"
#include "QCADView.h"
#include "ui/UiScale.h"

#include <QActionGroup>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QWidgetAction>

namespace {
// Pair the zone's grey background with the corresponding cell colour.
QIcon phaseSwatch(int phase)
{
    static const QColor zones[] = {CLOCK_ZONE_0, CLOCK_ZONE_1, CLOCK_ZONE_2, CLOCK_ZONE_3};
    static const QColor cells[] = {PARSE_0, PARSE_1, PARSE_2, PARSE_3};
    QPixmap image(40, 40);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#697888"), 2));
    painter.setBrush(phase < 0 ? QColor(Qt::white) : zones[phase]);
    painter.drawRoundedRect(QRectF(2, 2, 36, 36), 4, 4);
    if (phase < 0) {
        painter.drawLine(4, 4, 36, 36);
    } else {
        painter.setPen(QPen(QColor("#384454"), 2));
        painter.setBrush(cells[phase]);
        painter.drawRect(QRectF(11, 11, 18, 18));
    }
    return QIcon(image);
}
}

bool QCADScene::showClockPhaseMenu(const QPointF &pos, const QPoint &screenPos)
{
    QPointer<QCADView> view = qobject_cast<QCADView *>(views().value(0));
    QPointer<QCADScene> guard(this);
    QMenu menu;
    menu.setObjectName("clockZoneMenu");
    const int scale = view ? UiScale::workspacePercent(view->window()->size()) : UiScale::percent();
    menu.setFont(UiScale::uiFont(scale));
    menu.setStyleSheet(UiScale::style(QStringLiteral(
        "QMenu { padding: 4px; }"
        "QMenu::item { padding: 4px 18px 4px 7px; }"
        "QMenu::item:checked { color: #144d81; font-weight: 600; }"
        "QMenu::separator { margin: 4px; }"
        "QLabel { background: transparent; padding: 4px 8px; font-size: 12px; color: #435269; }"), scale));
    connect(this, &QCADScene::clockRegionsChanged, &menu, &QMenu::close);
    connect(this, &QObject::destroyed, &menu, &QMenu::close);
    if (!clockGridVisible) {
        auto *show = menu.addAction(tr("Show Clock Zones"));
        show->setObjectName("showClockZones");
        if (menu.exec(screenPos) == show && guard) emit showClockZonesRequested();
        return true;
    }

    const auto clock = clockSchemeAt(pos);
    const auto region = clockZoneRectAt(pos);
    const int cells = visitZoneCells(region).cells;
    const auto title = clock ? tr("Clock Zone") : tr("New Clock Zone");
    const auto count = cells == 1 ? tr("1 cell") : tr("%1 cells").arg(cells);
    auto *header = new QWidgetAction(&menu);
    auto *label = new QLabel(QString("<b>%1</b> &nbsp;(%2, %3)<br>%4")
        .arg(title).arg(qRound(region.center().x())).arg(qRound(region.center().y()))
        .arg(cells ? tr("%1 across all layers").arg(count) : tr("No cells in this zone")));
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    header->setDefaultWidget(label);
    header->setEnabled(false);
    menu.addAction(header);
    menu.addSeparator();

    QActionGroup choices(&menu);
    for (const int phase : {0, 1, 2, 3, -1}) {
        const bool current = clock && clock.phase == phase;
        QString caption = phase < 0 ? tr("Unassigned") : tr("Phase %1").arg(QString("&%1").arg(phase));
        // Some Qt platform styles draw the icon instead of a check mark.
        if (current) caption += "\t" + tr("Current");
        auto *action = menu.addAction(phaseSwatch(phase), caption);
        action->setObjectName(phase < 0 ? "unsetZonePhase" : QString("setZonePhase%1").arg(phase));
        choices.addAction(action);
        action->setCheckable(true);
        action->setChecked(current);
        action->setData(phase);
    }
    QAction *remove = nullptr;
    if (clock) {
        menu.addSeparator();
        remove = menu.addAction(tr("Delete Clock Zone"));
        remove->setObjectName("deleteClockZone");
    }

    if (view) view->setClockMenuTarget(region);
    auto *chosen = menu.exec(screenPos);
    if (view) view->setClockMenuTarget({});
    if (!chosen || !guard || !clockGridVisible) return true;
    // The popup runs a nested event loop. Undo or a reload can replace the
    // target while it is open, even when the new grid has the same size.
    const auto current = clockSchemeAt(pos);
    if (current.item != clock.item || current.fastIndex != clock.fastIndex ||
        current.region != clock.region || current.phase != clock.phase) return true;
    if (chosen == remove) deleteClockScheme(current);
    else if (choices.actions().contains(chosen)) insertOrUpdateClockScheme(pos, chosen->data().toInt());
    return true;
}
