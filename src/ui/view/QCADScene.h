#ifndef QCADSCENE_H
#define QCADSCENE_H

#include <QWidget>
#include <QGraphicsScene>
#include <QPainter>
#include "config.h"
#include <QSet>
#include <QHash>
#include <QSharedData>
#include <functional>
#include "ui/items/QCADCellItem.h"
#include "ui/items/QCATile.h"
#include "ui/items/QCADClockScheme.h"
#include<QDebug>


class QCADScene : public QGraphicsScene
{

   Q_OBJECT
public:
    static constexpr int FastLayerRole = 0x1001;
    static constexpr int FastIndexRole = 0x1002;
    static constexpr int FastClockRole = 0x1003;
    static constexpr int DisplacedLabelRole = 0x1004;

    // Only pasted off-grid or imported cells need more than the mapped grid
    // record. Share this data between the clipboard, layers and undo history.
    struct CellDetails : QSharedData {
        QPointF offset;
        QRectF localBounds;
        std::shared_ptr<const simon::QCACell> importedCell;
    };

    struct FastCellRecord {
        int x = 0;
        int y = 0;
        int layer = 0;
        int phase = 0;
        CellType type = CellType::NormalCell;
        QString name;
        QSharedDataPointer<CellDetails> details{};

        static FastCellRecord fromItem(const QCADCellItem &item, QPointF center, int layer);
        QPointF center() const {
            return details ? QPointF(x, y) + details->offset : QPointF(x, y);
        }
        QCADCellItem *createItem() const;
    };

    struct ClockRegionRecord {
        int x = 0;
        int y = 0;
        int phase = 0;
    };

    QCADScene(QObject *parent = Q_NULLPTR): QGraphicsScene(parent),
                                            currentMode(EditMode::Select),
                                            myCellType(CellType::NormalCell),
                                            currentLayerIndex(0),
                                            currentClockIndex(0)
    {

    }

    void setEditMode(EditMode mode);

    void setItemType(CellType type);
    void setCurrentClockIndex(int _clockPhase);
    void setCurrentLayerIndex(int _layer);

    ~QCADScene();

    static QPointF snapToGrid(const QPointF &position);

    using QGraphicsScene::addItem;
    void addItem(QCADClockScheme *clock);
    int countClockSchemePhaseChanges(const int phases[4][4]);
    bool placeClockScheme(const int phases[4][4]);
    QRectF clockZoneRectAt(const QPointF &pos) const;
    qca_tile::Declarations declaredTiles;
    qca_tile::Declaration previewTile;
    auto tileKey(int layer, const QPointF &pos) const
    {
        const auto center = clockCenterForPosition(pos).toPoint();
        return std::make_tuple(layer, center.x(), center.y());
    }
    void forgetTileAt(int layer, const QPointF &pos)
    {
        if (declaredTiles.isEmpty()) return;
        const auto key = tileKey(layer, pos);
        // Leave the map shared with the undo stack when the edit is elsewhere.
        if (declaredTiles.contains(key)) declaredTiles.remove(key);
    }
    qca_tile::Declarations matchingTiles(const QList<QGraphicsItem *> &cells,
                                         qca_tile::Declarations candidates) const;
    void transferTiles(const qca_tile::Declarations &tiles, QPoint offset, int layerShift = 0);
    void setPlacementTile(const QVector<qca_tile::Site> &sites) { placementTile = sites; }
    const QVector<qca_tile::Site> &tileSites() const { return placementTile; }
    void drawTilePreview(QPainter *painter, const QRectF &zone);
    // Scoped to a single viewport paint. Only suppress a cell label when
    // that particular tile will be rendered by the view.
    struct TileGlyph {
        qca_tile::Logic logic;
        int phase = -1;
        QString name;
    };
    using TileOverlay = QHash<QPair<int, int>, TileGlyph>;
    const TileOverlay *tileOverlay = nullptr;
    bool coveredByTile(const QPointF &position) const;
    void visitTileCells(const QRectF &rect, const std::function<void(const FastCellRecord &)> &visit) const;
    int syncCellPhasesToZones();
    // int caculateCellatCsPhase(QPointF _cellPos);

    void clearPhaseRecord();
    void notifyClockRegionsChanged();
    void beginFastRenderBuild(int layerCount);
    bool addFastCell(int x, int y, int layer, int phase, CellType type, const QString &name = QString());
    bool addFastCell(const FastCellRecord &record);
    // Takes ownership of the newly created item, including on a rejected placement.
    bool insertFastCell(QCADCellItem *cell, int layer);
    void addFastClock(int x, int y, int phase);
    void finalizeFastRenderBuild();
    void placeCellLabels(QCADCellItem *inserted = nullptr);
    static constexpr qreal MaxCellLabelScale = 2.5;
    qreal cellLabelScale(qreal lod) const;
    void clearFastRender();
    bool hasFastRender() const;
    bool usesFastCells() const { return fastRenderEnabled; }
    quint64 fastCellRevision() const { return cellRevision; }
    QRectF fastRenderBounds() const;
    QRectF exportContentBounds() const;
    const QVector<QVector<FastCellRecord>>& fastCellsByLayer() const;
    void replaceFastCells(const QVector<QVector<FastCellRecord>> &cellsByLayer);
    void replaceFastClockRegions(const QVector<ClockRegionRecord> &regions);
    void setFastLayerVisible(int layer, bool visible);
    bool isFastLayerVisible(int layer) const;
    bool isFastCellOccupied(int layer, int x, int y) const;
    void selectFastCells(int layer, int firstIndex);
    bool setCellPhase(QCADCellItem *cellItem, int phase);
    void updateFastCellPosition(int layer, int index, int x, int y);
    void updateFastCellPhase(int layer, int index, int phase);
    void updateFastCellName(int layer, int index, const QString &name);
    void removeFastCell(int layer, int index);
    bool undoFastInsertion(int layer, const QVector<FastCellRecord> &before);
    void setHighQualityMode(bool enabled);
    bool isHighQualityMode() const;
    void setClockGridVisible(bool visible);
    bool isClockGridVisible() const;
    QVector<ClockRegionRecord> clockRegions() const;
    void restoreClockRegions(const QVector<ClockRegionRecord> &regions);
    void renderForExport(QPainter *painter,
                         const QRectF &target = QRectF(),
                         const QRectF &source = QRectF(),
                         Qt::AspectRatioMode aspectRatioMode = Qt::KeepAspectRatio);

protected:
    void drawBackground(QPainter* painter, const QRectF &rect) override;
    void drawForeground(QPainter* painter, const QRectF &rect) override;
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;

private:
    static quint64 packTileKey(int x, int y);
    void appendInteractiveFastCell(QCADCellItem *item);
    void rebuildFastLayerIndex(int layer);
    void rebuildInteractiveFastLayer();
    void clearInteractiveFastLayer();
    bool shouldUseInteractiveFastLayer() const;
    void rebuildFastClockOverlay();
    void clearFastClockOverlay();
    void drawFastClockRecords(QPainter *painter, const QRectF &rect);
    void drawFastCellRecords(QPainter *painter, const QRectF &rect);
    void drawFastCell(QPainter *painter, const FastCellRecord &cell, qreal lod);
    QColor colorForPhase(int phase) const;
    QPointF clockCenterForPosition(const QPointF &pos) const;
    QRectF cellZoneRect(int x, int y) const;
    struct ClockHit {
        QCADClockScheme *item = nullptr;
        int fastIndex = -1;
        QRectF region;
        int phase = -1;
        explicit operator bool() const { return region.isValid(); }
    };
    void indexHiddenClock(const QCADClockScheme *clock);
    ClockHit clockSchemeAt(const QPointF &pos, const QList<QGraphicsItem *> *hits = nullptr) const;
    int phaseAtPosition(const QPointF &pos, int fallbackPhase, const QList<QGraphicsItem *> *hits = nullptr) const;
    void insertOrUpdateClockScheme(const QPointF &pos, int phase);
    bool showClockPhaseMenu(const QPointF &pos, const QPoint &screenPos);
    void applyClockPhase(const ClockHit &clock, int phase);
    void deleteClockScheme(const ClockHit &clock);
    struct ZoneEdit { int cells = 0; int changed = 0; };
    ZoneEdit visitZoneCells(const QRectF &region, const std::function<int(QPointF)> &phaseAt = {},
                            bool apply = true);
    void commitEdit();
    void updateFastBounds();
    int normalizedCellPhase(int phase) const;
    QVector<qca_tile::Site> placementTile;
    QString tileConflict(const QRectF &zone) const;
    void placeTileAt(const QPointF &pos);

    EditMode currentMode;
    CellType myCellType;

    int currentLayerIndex;
    int currentClockIndex;
    bool highQualityMode = false;
    bool exportRenderMode = false;
    bool clockGridVisible = true;
    bool fastRenderEnabled = false;
    QRectF fastBounds;
    QVector<QVector<FastCellRecord>> fastCellsPerLayer;
    QVector<bool> fastLayerVisible;
    struct CellBin {
        QVector<int> indices;
        QVector<QPoint> points; // Same order as indices, ready for batched overview drawing.
        void append(int index, const FastCellRecord &cell)
        {
            indices.append(index);
            points.append({cell.x, cell.y});
        }
    };
    quint64 cellRevision = 0;
    QVector<QHash<quint64, CellBin>> fastCellTilesPerLayer;
    QVector<QSet<quint64>> fastCellOccupancyPerLayer;
    QVector<ClockRegionRecord> fastClocks;
    QHash<quint64, QVector<int>> fastClockTiles;
    QSet<quint64> fastClockOccupancy;
    QVector<QGraphicsItem*> fastClockOverlayItems;
    int interactiveFastLayerIndex = -1;
    QVector<QGraphicsItem*> interactiveFastLayerItems;
    QHash<quint64, QVector<ClockRegionRecord>> hiddenClockTiles;


private:

signals:
    void tileRequested(QPoint center, int phase);
    void tileRejected(const QString &reason);
    void cellItemInserted(QCADCellItem * item);
    void clockPhaseInserted(QCADClockScheme * item);
    void clockRegionsChanged();
    void clockZoneEdited();
    void showClockZonesRequested();


};

#endif
