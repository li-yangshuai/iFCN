#ifndef HFUT_GUI_QCADVIEW_H
#define HFUT_GUI_QCADVIEW_H

#include "layout/LayoutOptions.h"
#include <QGraphicsView>
#include<QWidget>
#include<QMouseEvent>
#include<QWheelEvent>
#include<QScrollBar>

class QResizeEvent;
class QGridLayout;

class QCADView : public QGraphicsView
{
    Q_OBJECT

    public:
        explicit QCADView(QWidget *parent = 0);
        void setHighQualityMode(bool enabled);
        bool isHighQualityMode() const;
        void setEmptyStateVisible(bool visible);
        bool isEmptyStateVisible() const;

        void setStartPanelEnabled(bool enabled);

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

    private:
        void ensurePanTargetVisible(const QPointF &targetCenter);

        QWidget *parentWindow;
        bool highQualityMode = false;
        void updateStartPanel();
        QWidget *startPanel = nullptr;
        QGridLayout *methodGrid = nullptr;
        int columns = 0;
        bool startPanelEnabled = true;
        bool emptyStateVisible = true;
        bool handPanning = false;
        QPoint lastPanPoint;
        //qreal zoom;

};

#endif 
