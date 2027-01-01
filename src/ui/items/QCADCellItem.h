#ifndef HFUT_GUI_QCADCELLITEM_H
#define HFUT_GUI_QCADCELLITEM_H

#include <QGraphicsItem>
#include <QDataStream>
#include <memory>
#include <simulation/simon.hpp>
#include"config.h"
#include <QtWidgets>



using namespace simon;

class QCADCellItem : public QGraphicsItem, public QCACell 
{
    public:
        enum {Type = UserType + 1};

        CellType qcaCellType() const {
            return myCellType;
        }

        int type() const override {return Type;}


        //加载.qca文件，读取文件，绘制qca电路图
        QCADCellItem(CellType _qcaCellType);

        // QCADCellItem();
        //鼠标点击，选择cell类型，放置cell
        QCADCellItem(double mousePointX, double mousePointY, int layerIdx = 0, int clockIdx = 0,
                     CellType type = CellType::NormalCell, QString name = "default",
                     std::shared_ptr<const QCACell> source = {});
        
        QCADCellItem(const QCACell &cell);
        QCADCellItem(const QCALayer &layer, std::size_t index);
        // Only deliberate label drags persist. Automatic collision avoidance
        // is recalculated when a layer is displayed.
        QPointF labelShift() const { return manualLabelShift; }
        void setLabelShift(QPointF shift);
        static QPointF qcaLabelOrigin() { return {0, -20}; }
        //QCADCellItem(const QCADCellItem &cellItem);
        CellType getCellType() const; 

        QPixmap image(int _clockIdx);
        void drawNormalCell(QPainter* painter, QColor _color);
        static void drawFixedCell(QPainter *painter, const QRectF &body, CellType type,
                                  const QCACell *model = nullptr, bool selected = false);
        void drawHoleCell(QPainter* painter, QColor _color);
        void drawCrossoverCell(QPainter* painter, QColor _color);

        QRectF boundingRect() const override;

        void createNameLabel(const QString &name);
       
    protected:
        
        void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override;

        void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
        void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;
        void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override;
        QVariant itemChange(GraphicsItemChange change, const QVariant &value) override;

        
    public:
        CellType myCellType;
        // Shared by undo, the clipboard and mapped layers. Dot positions use
        // offsets from the center, just like the graphics item itself.
        std::shared_ptr<const QCACell> importedCell;
        // QGraphicsProxyWidget *proxyWidget;
        // QLabel *nameLabel;
        QString IOName;
        QGraphicsSimpleTextItem* nameLabel;

    private:
        QPointF manualLabelShift;
};

QDataStream &operator<<(QDataStream &out, const QCADCellItem &cellItem);
//QDataStream &operator>>(QDataStream &in, QCADCellItem &cellItem);


#endif //HFUT_GUI_QCADCELLITEM_H
