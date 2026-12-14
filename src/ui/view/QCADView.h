#ifndef HFUT_GUI_QCADVIEW_H
#define HFUT_GUI_QCADVIEW_H

#include "layout/LayoutOptions.h"
#include <QGraphicsView>
#include <QImage>
#include<QWidget>
#include<QMouseEvent>
#include<QWheelEvent>
#include<QScrollBar>

class QResizeEvent;
class QGridLayout;
class QScrollArea;

class QCADView : public QGraphicsView
{
    Q_OBJECT

    public:
        explicit QCADView(QWidget *parent = 0);
        void fitLayout(const QRectF &rect);
        void setHighQualityMode(bool enabled);
        bool isHighQualityMode() const;
        void setCellGridVisible(bool visible);
        bool isCellGridVisible() const { return cellGridVisible; }
        void setEmptyStateVisible(bool visible);
        bool isEmptyStateVisible() const;

        void setStartPanelEnabled(bool enabled);
        void setSearchPreview(const QImage &image, const QString &caption);

    signals:
        void layoutRequested(LayoutMethod method);
        void openRequested();

    protected:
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

        QWidget *parentWindow;
        QRectF fittedBounds;
        QTransform fittedViewport;
        bool highQualityMode = false;
        bool cellGridVisible = false;
        void updateStartPanel();
        QScrollArea *startScroll = nullptr;
        QWidget *startPanel = nullptr;
        QGridLayout *methodGrid = nullptr;
        int columns = 0;
        int startScale = 0;
        QImage searchPreview;
        QString previewCaption;
        bool startPanelEnabled = true;
        bool emptyStateVisible = true;
        bool handPanning = false;
        QPoint lastPanPoint;
        //qreal zoom;

};

#endif 
