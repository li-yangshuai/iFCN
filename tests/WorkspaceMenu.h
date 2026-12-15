#pragma once

#include <QMenu>
#include <QMenuBar>
#include <cassert>

// Only count commands exposed by the active tab's menu bar. On narrow
// windows the last menus appear under More, in the same order.
inline QList<QAction *> workspaceMenus(QMenuBar *bar)
{
    if (bar->isNativeMenuBar()) return bar->actions();
    auto *controls = bar->cornerWidget(Qt::TopRightCorner);
    QList<QAction *> reachable;
    for (auto *action : bar->actions()) {
        const auto bounds = bar->actionGeometry(action);
        assert(!bounds.isEmpty() && bar->rect().contains(bounds));
        assert(!controls || !bounds.intersects(controls->geometry()));
        assert(bar->actionAt(bounds.center()) == action);
        if (action->menu() && action->menu()->objectName() == "menuOverflow")
            reachable.append(action->menu()->actions());
        else
            reachable.append(action);
    }
    return reachable;
}
