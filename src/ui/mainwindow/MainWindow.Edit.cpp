#include "ui/mainwindow/MainWindow.h"

#include <QApplication>
#include <QClipboard>
#include <QDockWidget>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QSignalBlocker>
#include <algorithm>
#include <limits>
#include <tuple>
#include <utility>

namespace {
struct ClipboardCell : QCADScene::FastCellRecord {
    bool followsZone;
};

// Layout tabs share a cell clipboard. Copying a circuit must not replace the
// system text clipboard used by the source editor.
QVector<ClipboardCell> cellClipboard;
qca_tile::Declarations tileClipboard;

bool canPasteCells(LayerComboBox *layers)
{
    const int active = layers->currentIndex();
    if (active < 0 || cellClipboard.isEmpty()) return false;
    // The clipboard is ordered by layer. Check each destination only once.
    const int shift = active - cellClipboard.first().layer;
    for (auto it = cellClipboard.cbegin(); it != cellClipboard.cend();) {
        const int layer = it->layer;
        if (layer + shift >= layers->count()) break; // New layers start visible.
        if (layers->GetItem(layer + shift)->checkState() != Qt::Checked) return false;
        it = std::upper_bound(it, cellClipboard.cend(), layer,
                              [](int value, const ClipboardCell &cell) { return value < cell.layer; });
    }
    return true;
}
}

void MainWindow::createEditActions()
{
    const auto action = [this](const char *name, const QString &title, QKeySequence::StandardKey key,
                               void (MainWindow::*slot)()) {
        auto *command = new QAction(title, this);
        command->setObjectName(QString::fromLatin1(name));
        command->setShortcuts(key);
        command->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        addAction(command);
        connect(command, &QAction::triggered, this, slot);
        return command;
    };
    copyAction = action("editCopy", tr("&Copy"), QKeySequence::Copy, &MainWindow::slotCopyItems);
    cutAction = action("editCut", tr("&Cut"), QKeySequence::Cut, &MainWindow::slotCutItems);
    pasteAction = action("editPaste", tr("&Paste"), QKeySequence::Paste, &MainWindow::slotPasteItems);
    deleteAction = action("editDelete", tr("&Delete"), QKeySequence::Delete, &MainWindow::slotDeleteItem);
    undoAction = action("editUndo", tr("&Undo"), QKeySequence::Undo, &MainWindow::slotUndo);
    redoAction = action("editRedo", tr("&Redo"), QKeySequence::Redo, &MainWindow::slotRedo);
    auto redoKeys = redoAction->shortcuts();
    for (const auto &key : {QKeySequence("Ctrl+Y"), QKeySequence("Ctrl+Shift+Z")})
        if (!redoKeys.contains(key)) redoKeys.append(key);
    redoAction->setShortcuts(redoKeys);
}

void MainWindow::connectEditActions()
{
    // A menu or toolbar click should act on the editor the user came from.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *next) {
        if (next && chatDock && chatDock->isAncestorOf(next)) {
            updateEditActions();
            return;
        }
        if (!next || !isAncestorOf(next) || qobject_cast<QMenu *>(next)
            || qobject_cast<QToolButton *>(next)) return;
        sourceEditTarget = next == verilogSourceEditor || verilogSourceEditor->isAncestorOf(next);
        updateEditActions();
    });
    connect(scene, &QGraphicsScene::selectionChanged, this, &MainWindow::updateEditActions);
    connect(verilogSourceEditor, &QPlainTextEdit::selectionChanged, this, &MainWindow::updateEditActions);
    connect(verilogSourceEditor, &QPlainTextEdit::cursorPositionChanged, this, &MainWindow::updateEditActions);
    connect(verilogSourceEditor, &QPlainTextEdit::undoAvailable, this, &MainWindow::updateEditActions);
    connect(verilogSourceEditor, &QPlainTextEdit::redoAvailable, this, &MainWindow::updateEditActions);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &MainWindow::updateEditActions);
    connect(layerComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::updateEditActions);
    connect(layerComboBox->model(), &QAbstractItemModel::dataChanged, this, &MainWindow::updateEditActions);
    // Switching or hiding a layer is a view change, so it does not create an
    // undo step. Remember the latest view just before the layer list changes.
    const auto rememberLayerView = [this] {
        if (restoringSnapshot || isBatchUpdating || undoSnapshotIndex < 0) return;
        auto &snapshot = undoSnapshots[undoSnapshotIndex];
        if (snapshot.layerVisible.size() != layerComboBox->GetNumRows()) return;
        snapshot.activeLayer = layerComboBox->currentIndex();
        for (int i = 0; i < snapshot.layerVisible.size(); ++i)
            snapshot.layerVisible[i] = layerComboBox->GetItem(i)->checkState() == Qt::Checked;
    };
    connect(layerComboBox->model(), &QAbstractItemModel::rowsAboutToBeInserted, this, rememberLayerView);
    connect(layerComboBox->model(), &QAbstractItemModel::rowsAboutToBeRemoved, this, rememberLayerView);
    connect(editMenu, &QMenu::aboutToShow, this, &MainWindow::updateEditActions);
    connect(verilogSourceDock, &QDockWidget::visibilityChanged, this, &MainWindow::updateEditActions);
}

bool MainWindow::editingSource() const
{
    return sourceEditTarget && verilogSourceEditor->isVisible();
}

void MainWindow::updateEditActions()
{
    if (isBatchUpdating || restoringSnapshot) return;
    // The chat inputs have their own native text actions and undo stacks.
    auto *focus = QApplication::focusWidget();
    if (focus && chatDock && chatDock->isAncestorOf(focus)) {
        for (auto *action : {cutAction, copyAction, pasteAction, deleteAction, undoAction, redoAction})
            action->setEnabled(false);
        return;
    }
    const bool source = editingSource();
    const bool writable = source ? !verilogSourceEditor->isReadOnly() : !isGatePreview();
    const auto cursor = verilogSourceEditor->textCursor();
    const auto *doc = verilogSourceEditor->document();
    bool selected = cursor.hasSelection();
    if (!source) {
        const auto items = scene->selectedItems();
        selected = std::any_of(items.cbegin(), items.cend(), [](auto *item) {
            return item->type() == QCADCellItem::Type;
        });
    }
    copyAction->setEnabled(selected);
    cutAction->setEnabled(selected && writable);
    deleteAction->setEnabled(writable && (selected || (source && !cursor.atEnd())));
    pasteAction->setEnabled(writable && (source ? verilogSourceEditor->canPaste() : canPasteCells(layerComboBox)));
    undoAction->setEnabled(writable && (source ? doc->isUndoAvailable() : undoSnapshotIndex > 0));
    redoAction->setEnabled(writable && (source ? doc->isRedoAvailable()
                                             : undoSnapshotIndex >= 0 && undoSnapshotIndex + 1 < undoSnapshots.size()));
    addLayerAction->setEnabled(!ioContractionPreviewActive && !isGatePreview());
    const int layer = layerComboBox->currentIndex();
    deleteLayerAction->setEnabled(!ioContractionPreviewActive && !isGatePreview() && layers.size() > 1
                                  && layer >= 0 && layer < layers.size());

    const auto tip = [](QAction *action, const QString &text) {
        if (action->statusTip() == text) return;
        action->setStatusTip(text);
        action->setToolTip(text + " (" + action->shortcut().toString(QKeySequence::NativeText) + ")");
    };
    tip(copyAction, source ? tr("Copy selected text") : tr("Copy selected cells"));
    tip(cutAction, source ? tr("Cut selected text") : tr("Cut selected cells"));
    tip(pasteAction, source ? tr("Paste text") :
        !cellClipboard.isEmpty() && !pasteAction->isEnabled() ? tr("Show the destination layers to paste cells")
                                                            : tr("Paste cells"));
    tip(deleteAction, source ? tr("Delete text") : tr("Delete selected cells"));
    tip(undoAction, source ? tr("Undo source edit") : tr("Undo layout edit"));
    tip(redoAction, source ? tr("Redo source edit") : tr("Redo layout edit"));
}

void MainWindow::refreshInputNames()
{
    QVector<QString> names;
    const auto &fast = scene->fastCellsByLayer();
    for (int i = 0; i < layers.size(); ++i) {
        if (scene->hasFastRender() && i < fast.size()) {
            for (const auto &cell : fast[i])
                if (cell.type == CellType::InputCell) names.append(cell.name);
        } else {
            for (auto *item : layers[i]) {
                const auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
                if (cell && cell->getCellType() == CellType::InputCell)
                    names.append(QString::fromStdString(simon::name(*cell)));
            }
        }
    }
    setInputNames(names);
}

bool MainWindow::copySelectedCells()
{
    QVector<ClipboardCell> cells;
    const auto selection = scene->selectedItems();
    for (auto *item : selection) {
        if (const auto *cell = qgraphicsitem_cast<QCADCellItem *>(item)) {
            const auto record = QCADScene::FastCellRecord::fromItem(*cell, cell->pos(), qRound(cell->zValue()));
            // The clipboard may outlive its source tab. Only follow destination
            // clocks for cells that matched an assigned zone when copied.
            const int phase = scene->clockPhaseAt(cell->pos());
            cells.append(ClipboardCell{record, phase >= 0 && phase == record.phase});
        }
    }
    if (cells.isEmpty()) return false;
    std::sort(cells.begin(), cells.end(), [](const ClipboardCell &a, const ClipboardCell &b) {
        return std::tie(a.layer, a.y, a.x) < std::tie(b.layer, b.y, b.x);
    });
    cellClipboard = std::move(cells);
    tileClipboard = scene->matchingTiles(selection, scene->declaredTiles);
    for (auto *widget : QApplication::allWidgets())
        if (auto *editor = qobject_cast<MainWindow *>(widget)) editor->updateEditActions();
    return true;
}

void MainWindow::slotCopyItems()
{
    if (editingSource()) return verilogSourceEditor->copy();
    if (copySelectedCells())
        customStatusBar->addMessage(tr("Copied %1 cell(s)").arg(cellClipboard.size()));
}

void MainWindow::slotCutItems()
{
    if (editingSource()) return verilogSourceEditor->cut();
    if (copySelectedCells()) {
        slotDeleteItem();
        customStatusBar->addMessage(tr("Cut %1 cell(s)").arg(cellClipboard.size()));
    }
}

void MainWindow::slotDeleteItem()
{
    if (editingSource()) {
        if (!verilogSourceEditor->isReadOnly()) verilogSourceEditor->textCursor().deleteChar();
        return;
    }
    QHash<int, QSet<int>> indices;
    QSet<QGraphicsItem *> regular;
    for (auto *item : scene->selectedItems()) {
        if (item->type() != QCADCellItem::Type || item->zValue() != layerComboBox->currentIndex()) continue;
        scene->forgetTileAt(qRound(item->zValue()), item->pos());
        const auto layer = item->data(QCADScene::FastLayerRole);
        const auto index = item->data(QCADScene::FastIndexRole);
        if (layer.isValid() && index.isValid()) indices[layer.toInt()].insert(index.toInt());
        else regular.insert(item);
    }
    if (indices.isEmpty() && regular.isEmpty()) return;
    scene->clearSelection();
    if (!regular.isEmpty()) {
        for (auto &layer : layers) {
            layer.erase(std::remove_if(layer.begin(), layer.end(), [&](auto *item) {
                return regular.contains(item);
            }), layer.end());
        }
        qDeleteAll(regular);
        scene->placeCellLabels();
    }
    if (!indices.isEmpty()) {
        // Rebuild the active proxy layer once, after collecting every index.
        auto cells = scene->fastCellsByLayer();
        for (auto it = indices.cbegin(); it != indices.cend(); ++it) {
            auto &layer = cells[it.key()];
            int write = 0;
            for (int i = 0; i < layer.size(); ++i) {
                if (it.value().contains(i)) continue;
                if (write != i) layer[write] = std::move(layer[i]);
                ++write;
            }
            layer.resize(write);
        }
        scene->replaceFastCells(cells);
    }
    refreshInputNames();
    setDirty(true);
    pushUndoSnapshot();
}

void MainWindow::slotPasteItems()
{
    if (editingSource()) return verilogSourceEditor->paste();
    if (!canPasteCells(layerComboBox)) return;
    const int active = layerComboBox->currentIndex();
    const int shift = active - cellClipboard.first().layer;
    // Find one collision-free translation for the entire group, including
    // different layers. Moving individual cells would break the wiring.
    QHash<int, QSet<quint64>> occupied;
    if (!scene->usesFastCells()) {
        for (int i = 0; i < layers.size(); ++i)
            for (auto *item : layers[i]) occupied[i].insert(packSceneCoord(qRound(item->x()), qRound(item->y())));
    } else {
        // A translation cannot separate two centers that share a mapped grid
        // site. Reject the group before changing the scene or its selection.
        for (int i = 1; i < cellClipboard.size(); ++i) {
            const auto &a = cellClipboard.at(i - 1);
            const auto &b = cellClipboard.at(i);
            if (a.layer == b.layer && a.x == b.x && a.y == b.y) {
                printToStatusBar(tr("Cannot paste cells that share a grid position in a mapped layout."));
                return;
            }
        }
    }
    // Keep complete tiles aligned. A selection of individual cells still
    // pastes at the nearest free cell pitch.
    const int step = tileClipboard.isEmpty() ? GRID_SIZE : CLOCK_SCHEME_SIZE_5;
    int offset = step;
    for (;;) {
        bool collision = false;
        for (const auto &cell : cellClipboard) {
            if (cell.x > std::numeric_limits<int>::max() - offset ||
                cell.y > std::numeric_limits<int>::max() - offset) return;
            const int x = cell.x + offset, y = cell.y + offset;
            const int layer = cell.layer + shift;
            if (scene->isFastCellOccupied(layer, x, y) || occupied[layer].contains(packSceneCoord(x, y))) {
                collision = true;
                break;
            }
        }
        // Empty sites inside a complete tile are part of its geometry. An
        // unrelated cell in a corner or inverter gap would break the gate,
        // even when none of the pasted cells overlaps it directly.
        for (auto it = tileClipboard.cbegin(); !collision && it != tileClipboard.cend(); ++it) {
            const auto &[layer, x, y] = it.key();
            const QPoint center(x + offset, y + offset);
            scene->visitTileCells(QRectF(center, QSizeF(1, 1)), [&](const QCADScene::FastCellRecord &cell) {
                if (cell.layer == layer + shift) collision = true;
            });
        }
        if (!collision) break;
        if (offset > std::numeric_limits<int>::max() - step) return;
        offset += step;
    }
    // A pasted group must be immediately movable. Large layers materialize
    // selected cells only while the selection tool is active.
    selectModeButton->setChecked(true);
    scene->clearSelection();
    ensureLayerExists(cellClipboard.last().layer + shift);
    for (const auto &cell : cellClipboard)
        scene->forgetTileAt(cell.layer + shift, QPoint(cell.x + offset, cell.y + offset));
    const bool fast = scene->usesFastCells();
    const auto &cells = scene->fastCellsByLayer();
    const int first = active < cells.size() ? cells.at(active).size() : 0;
    // Port names identify vector columns and output traces across layers.
    // Reserve the group's original names before allocating any suffixes.
    const auto isPort = [](CellType type) {
        return type == CellType::InputCell || type == CellType::OutputCell;
    };
    QSet<QString> reserved, used;
    for (const auto &cell : std::as_const(cellClipboard))
        if (isPort(cell.type)) reserved.insert(cell.name);
    if (!reserved.isEmpty()) used = scene->portNames();
    QHash<QString, int> suffix;
    {
        const QSignalBlocker selection(scene);
        for (auto cell : std::as_const(cellClipboard)) {
            if (isPort(cell.type)) {
                if (cell.name.trimmed().isEmpty())
                    cell.name = cell.type == CellType::InputCell ? QStringLiteral("in") : QStringLiteral("out");
                if (used.contains(cell.name)) {
                    const auto base = cell.name;
                    auto &index = suffix[base];
                    do {
                        cell.name = base + '_' + QString::number(++index);
                    } while (used.contains(cell.name) || reserved.contains(cell.name));
                }
                used.insert(cell.name);
            }
            cell.x += offset;
            cell.y += offset;
            cell.layer += shift;
            if (cell.followsZone) {
                const int phase = scene->clockPhaseAt(cell.center());
                if (phase >= 0) cell.phase = phase;
            }
            if (fast) {
                scene->addFastCell(cell);
            } else {
                auto *item = cell.createItem();
                addCellToScene(item, cell.layer);
                item->setSelected(true);
            }
        }
    }
    if (fast) {
        scene->finalizeFastRenderBuild();
        scene->selectFastCells(active, first);
    }
    scene->transferTiles(tileClipboard, QPoint(offset, offset), shift);
    refreshInputNames();
    setDirty(true);
    pushUndoSnapshot();
    customStatusBar->addMessage(tr("Pasted %1 cell(s)").arg(cellClipboard.size()));
}
