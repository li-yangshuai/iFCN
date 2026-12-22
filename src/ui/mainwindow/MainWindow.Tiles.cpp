#include "ui/mainwindow/MainWindow.h"
#include "ui/UiScale.h"
#include "ui/widgets/LibraryPage.h"

#include <QIconEngine>
#include <QSignalBlocker>
#include <algorithm>
#include <utility>

namespace
{
using qca_tile::Kind;

// Render at the requested pixel size. Downsampling a full cell image loses
// the two opposite charge diagonals that distinguish AND from OR.
class TilePreview final : public QIconEngine
{
public:
    TilePreview(QVector<qca_tile::Site> sites, int phase) : sites(std::move(sites)), phase(phase) {}
    QIconEngine *clone() const override { return new TilePreview(sites, phase); }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap image(size);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        paint(&painter, image.rect(), mode, state);
        return image;
    }

    void paint(QPainter *p, const QRect &rect, QIcon::Mode, QIcon::State) override
    {
        static const QColor phases[] = {PARSE_0, PARSE_1, PARSE_2, PARSE_3};
        const bool dark = UiScale::isDark();
        const QColor guide = dark ? QColor("#586171") : QColor("#b4bfcc");
        const QColor ink("#192637");
        const qreal step = qMin(rect.width(), rect.height()) / 5.0;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->translate(QRectF(rect).center());
        p->scale(step, step);
        p->setPen(Qt::NoPen);
        p->setBrush(guide);
        for (int y = -2; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x)
                p->drawEllipse(QPointF(x, y), 0.09, 0.09);
        for (const auto &site : sites) {
            const bool high = site.type == CellType::FixedCell_1;
            const bool fixed = high || site.type == CellType::FixedCell_0;
            QColor fill = phases[qBound(0, phase, 3)];
            if (site.type == CellType::InputCell)
                fill = INPUT_COLOR;
            else if (site.type == CellType::OutputCell)
                fill = OUTPUT_COLOR;
            else if (fixed)
                fill = Qt::black;
            const QPointF center = site.offset;
            p->setBrush(fill);
            p->setPen(QPen(dark && fixed ? QColor("#c2c9d5") : ink, 0.11));
            p->drawRect(QRectF(center - QPointF(0.44, 0.44), QSizeF(0.88, 0.88)));
            p->setPen(Qt::NoPen);
            p->setBrush(fixed ? QColor(Qt::white) : QColor(16, 33, 46, 155));
            const qreal radius = fixed ? 0.15 : 0.085;
            for (int dy : {-1, 1})
                for (int dx : {-1, 1})
                    if (!fixed || (dx != dy) == high)
                        p->drawEllipse(center + QPointF(dx * 0.19, dy * 0.19), radius, radius);
        }
        p->restore();
    }

private:
    QVector<qca_tile::Site> sites;
    int phase;
};

bool isPort(CellType type)
{
    return type == CellType::InputCell || type == CellType::OutputCell;
}
} // namespace

void MainWindow::createTilePage()
{
    tileGroup = new QButtonGroup(this);
    QList<QWidget *> tools;
    const auto add = [&](Kind kind, const char *name, const QString &label, const QString &tip) {
        auto *button = new LibraryTile(label);
        button->setObjectName(QStringLiteral("tile") + name);
        button->setToolTip(tip);
        tileGroup->addButton(button, int(kind));
        tools.append(button);
    };
    add(Kind::And, "And", "AND", tr("Two-input AND gate with a fixed 0"));
    add(Kind::Or, "Or", "OR", tr("Two-input OR gate with a fixed 1"));
    add(Kind::Maj, "Maj", "MAJ", tr("Three-input majority gate"));
    add(Kind::Not, "Not", "NOT", tr("Inverter with a diagonal coupling gap"));
    add(Kind::Wire, "Wire", tr("Wire"), tr("Straight wire across one clock zone"));
    add(Kind::Bend, "Bend", tr("Bend"), tr("Turn a wire by 90°"));
    add(Kind::Fork, "Fork", tr("Fanout 2"), tr("Split one signal into two branches"));
    add(Kind::Fan3, "Fan3", tr("Fanout 3"),
        tr("Split one signal into three branches. All four arms are connected."));
    add(Kind::Input, "Input", tr("Input"), tr("Drive a wire from an input at the center of the tile"));
    add(Kind::Output, "Output", tr("Output"), tr("End a wire at an output in the center of the tile"));
    tileGroup->button(int(Kind::Wire))->setChecked(true);

    tileRotate = new QToolButton;
    tileRotate->setObjectName("tileRotate");
    tileRotate->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    tileRotate->setAccessibleName(tr("Rotate tile"));
    tileRotate->setToolTip(tr("Rotate clockwise by 90° (R)"));
    tileMirror = new QToolButton;
    tileMirror->setObjectName("tileMirror");
    tileMirror->setText(tr("Mirror"));
    tileMirror->setToolTip(tr("Flip the tile vertically before rotation (F)"));
    tileMirror->setCheckable(true);
    tilePins = new QCheckBox(tr("I/O pins"));
    tilePins->setObjectName("tilePins");
    tilePins->setToolTip(tr("Add input and output cells to test a tile by itself. Turn off to connect tiles."));
    auto *page = libraryPage(tools, {2, 4, 5}); // Gates, wires, ports.
    tilePage = page;
    page->setObjectName("qcaTiles");
    auto *grid = static_cast<QGridLayout *>(page->widget()->layout());
    const int row = grid->rowCount() - 1;
    grid->setRowStretch(row, 0);
    grid->setRowStretch(row + 2, 1);
    tileRotate->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    tileMirror->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    grid->addWidget(tileRotate, row, 0);
    grid->addWidget(tileMirror, row, 1);
    grid->addWidget(tilePins, row + 1, 0, 1, 2);
    const int index = toolBox->addTab(page, tr("Tiles"));
    toolBox->setTabToolTip(index, tr("Place gates and wires on the 5 × 5 clock grid. Zoom out for gate names and fan-in → fan-out. Blue arrows enter, orange arrows leave."));

    const auto refresh = [this] {
        tileRotate->setText(QStringLiteral("%1°").arg(tileTurns * 90));
        const int phase = selectedClockPhase();
        for (auto *button : tileGroup->buttons()) {
            const auto kind = Kind(tileGroup->id(button));
            button->setIcon(QIcon(new TilePreview(
                qca_tile::sites(kind, tileTurns, tileMirror->isChecked(), tilePins->isChecked()), phase)));
        }
        updateTileTool();
    };
    const auto activate = [this] {
        insertModeButton->setChecked(true);
        updateTileTool();
        view->setFocus();
        customStatusBar->addMessage(tr("Click a clock zone to place %1. R rotates, F mirrors, Esc finishes.")
                                        .arg(tileGroup->checkedButton()->text()));
    };
    connect(tileGroup, qOverload<QAbstractButton *>(&QButtonGroup::buttonClicked), this, activate);
    connect(tileRotate, &QToolButton::clicked, this, [this, refresh, activate] {
        tileTurns = (tileTurns + 1) % 4;
        refresh();
        activate();
    });
    const QList<QAbstractButton *> switches{tileMirror, tilePins};
    for (auto *button : switches) {
        connect(button, &QAbstractButton::toggled, this, refresh);
        connect(button, &QAbstractButton::clicked, this, activate);
    }
    connect(clockComboBox, qOverload<int>(&QComboBox::currentIndexChanged), this, refresh);
    connect(toolBox, &QTabWidget::currentChanged, this, &MainWindow::updateTileTool);
    // A change to one cell can reveal or hide an entire tile.
    connect(scene, &QGraphicsScene::selectionChanged, this, [this] {
        if (view->tileOverviewVisible()) view->viewport()->update();
    });
    connect(this, &MainWindow::designEdited, this, [this] {
        if (view->tileOverviewVisible()) view->viewport()->update();
        if (!scene->tileSites().isEmpty())
            view->setZonePreview(true);
    });
    connect(scene, &QCADScene::tileRequested, this, &MainWindow::insertTile);
    connect(scene, &QCADScene::tileRejected, this,
            [this](const QString &reason) { customStatusBar->addMessage(reason); });
    refresh();
}

void MainWindow::updateTileTool()
{
    const bool tileDesign = tilePage && toolBox->currentWidget() == tilePage;
    const bool active = tileDesign && currentMode == EditMode::Insert;
    view->setTileDesignActive(tileDesign);
    if (active)
        scene->previewTile = {Kind(tileGroup->checkedId()), tileTurns, tileMirror->isChecked(), tilePins->isChecked()};
    scene->setPlacementTile(active ? qca_tile::sites(Kind(tileGroup->checkedId()), tileTurns,
                                                     tileMirror->isChecked(), tilePins->isChecked())
                                   : QVector<qca_tile::Site>{});
    view->setZonePreview(active || currentMode == EditMode::ClockScheme);
}

void MainWindow::insertTile(QPoint center, int phase)
{
    const int layer = layerComboBox->currentIndex();
    const auto sites = scene->tileSites();
    if (layer < 0 || layer >= layers.size() || sites.isEmpty() || isBatchUpdating || restoringSnapshot)
        return;

    // Only collect port names when creating pins. Plain routing tiles never
    // need to scan the rest of the circuit for a free signal name.
    QSet<QString> taken;
    const bool withPorts =
        std::any_of(sites.cbegin(), sites.cend(), [](const auto &s) { return isPort(s.type); });
    if (withPorts) {
        for (const auto &records : scene->fastCellsByLayer())
            for (const auto &cell : records)
                if (isPort(cell.type))
                    taken.insert(cell.name);
        for (const auto &items : std::as_const(layers))
            for (const auto *item : items)
                if (const auto *cell = qgraphicsitem_cast<const QCADCellItem *>(item))
                    if (isPort(cell->getCellType()))
                        taken.insert(QString::fromStdString(simon::name(*cell)));
    }
    int input = 0, output = 0;
    const auto portName = [&](CellType type) -> QString {
        if (!isPort(type))
            return {};
        const bool in = type == CellType::InputCell;
        int &number = in ? input : output;
        QString name;
        do {
            name = QString(in ? "in%1" : "out%1").arg(number++);
        } while (taken.contains(name));
        return name;
    };

    // QCADScene has checked the whole footprint on this layer. Commit it in
    // one event, with one history entry and no transient input vector lists.
    {
        const QSignalBlocker signalsBlocked(this);
        for (const auto &site : sites) {
            const auto pos = center + site.offset * GRID_SIZE;
            auto *cell = new QCADCellItem(pos.x(), pos.y(), layer, phase, site.type, portName(site.type));
            if (scene->usesFastCells()) {
                scene->insertFastCell(cell, layer);
            } else {
                addCellToScene(cell, layer);
            }
        }
    }
    scene->declaredTiles.insert({layer, center.x(), center.y()}, scene->previewTile);
    if (withPorts)
        refreshInputNames();
    setDirty(true);
    pushUndoSnapshot();
    view->tilePlaced(center);
    customStatusBar->addPlacementMessage(tr("Placed %1 · %2 cells · Clock %3")
                                             .arg(tileGroup->checkedButton()->text())
                                             .arg(sites.size())
                                             .arg(phase));
}
