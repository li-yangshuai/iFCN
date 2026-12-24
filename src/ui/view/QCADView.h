#ifndef HFUT_GUI_QCADVIEW_H
#define HFUT_GUI_QCADVIEW_H

#include "layout/LayoutOptions.h"
#include "ui/PreviewMode.h"
#include "QCADScene.h"
#include <QCache>
#include <QPointer>
#include <QHash>
#include <QGraphicsView>
#include <QImage>
#include<QWidget>
#include<QMouseEvent>
#include<QWheelEvent>
#include<QScrollBar>

class QResizeEvent;
class GateLevelMapping;

class QCADView : public QGraphicsView
{
    Q_OBJECT

    public:
        explicit QCADView(QWidget *parent = 0);
        void setDocumentTabHeight(int height);
        void fitLayout(const QRectF &rect);
        qreal minimumCanvasScale() const;
        void setCanvasScale(qreal scale, QPoint anchor);
        static bool useCellCache(const QGraphicsScene *canvas);
        void setHighQualityMode(bool enabled);
        bool isHighQualityMode() const;
        void setCellGridVisible(bool visible);
        bool isCellGridVisible() const { return cellGridVisible; }
        void setZonePreview(bool active, bool singleCell = false);
        void setPreviewMode(PreviewMode mode);
        PreviewMode previewMode() const { return preview; }
        bool tileOverviewVisible() const;
        void setTileMapping(const GateLevelMapping &mapping);
        void tilePlaced(const QPoint &center);
        void setClockMenuTarget(const QRectF &region);
        void setEmptyStateVisible(bool visible);
        bool isEmptyStateVisible() const;

        void setStartPanelEnabled(bool enabled);
        void setSourceReady(bool ready);
        void refreshRecentDesigns();
        static void rememberDesign(const QString &path);
        void setSearchPreview(const QImage &image, const QString &caption);

    signals:
        void canvasScaleChanged(qreal scale);
        void canvasEmptyChanged();
        void layoutRequested(LayoutMethod method);
        void openRequested();
        void manualRequested();
        void importRequested();
        void recentRequested(const QString &path);

    protected:
        bool viewportEvent(QEvent *event) override;
        void scrollContentsBy(int dx, int dy) override;
        void mousePressEvent(QMouseEvent *event) override;
        // void mouseClickedEvent(QMouseEvent *event) override;
        void mouseMoveEvent(QMouseEvent *event) override;
        void mouseReleaseEvent(QMouseEvent *event) override;
        void wheelEvent(QWheelEvent *event) override;
        void resizeEvent(QResizeEvent *event) override;
        void paintEvent(QPaintEvent *event) override;
        void drawForeground(QPainter *painter, const QRectF &rect) override;

    private:
        void ensurePanTargetVisible(const QPointF &targetCenter);
        void updateClockHighlight();
        void drawGrid(QPainter *painter, const QRectF &rect) const;

        QWidget *parentWindow;
        QRectF fittedBounds;
        QTransform fittedViewport;
        bool cacheCells = true;
        bool highQualityMode = false;
        bool cellGridVisible = false;
        bool zonePreview = false;
        bool cellBrush = false;
        PreviewMode preview = PreviewMode::Auto;
        struct MappedTile {
            qca_tile::Logic logic;
            QVector<int> footprint;
        };
        QHash<QPair<int,int>, MappedTile> mappedTiles;
        QPointer<QCADScene> cachedScene;
        quint64 cachedRevision = 0;
        qca_tile::Declarations cachedDeclarations;
        QCache<QPair<int,int>, QCADScene::TileOverlay> tileBins{512};
        QCADScene::TileOverlay recognizeTiles(const QCADScene *canvas, const QRectF &rect) const;
        void paintWithTiles(QPaintEvent *event, QCADScene *canvas);
        void drawTileOverview(QPainter *painter, const QCADScene *canvas, const QRectF &rect) const;
        bool placedHere = false;
        QPoint clockPointer{-1, -1};
        QRectF clockMenuTarget;
        QRectF clockHighlight;
        class StartPanel;
        StartPanel *startPanel = nullptr;
        void createStartPanel();
        void updateStartPanel();
        QImage searchPreview;
        QString previewCaption;
        bool startPanelEnabled = true;
        bool emptyStateVisible = true;
        bool handPanning = false;
        QPoint lastPanPoint;
        //qreal zoom;

};

#endif 
