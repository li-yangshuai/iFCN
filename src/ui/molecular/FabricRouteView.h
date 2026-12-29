#pragma once
#include <QImage>
#include <QJsonObject>
#include <QPainterPath>
#include <QTransform>
#include <QWidget>
#include <functional>

QString fabricRouteLabel();
QString fabricRouteTip();
QString fabricRouteUnavailableReason();
void showFabricRoutes(QWidget *editor);

namespace fabric
{
QString t(const char *english, const char *chinese);
QColor netColor(int i);

class Canvas final : public QWidget
{
  public:
    explicit Canvas(QWidget *parent);
    void load(const QJsonObject &view);
    void fit();
    void zoom(double factor, QPointF anchor = QPointF(-1, -1));
    void focus(int net);
    void select(int net);
    void focusLut(int index);
    void molecules();
    QPoint target() const { return mag > 1.01 ? QPoint(int(center.x()), int(center.y())) : QPoint(-1, -1); }
    void locateProbe(QPoint tile);
    void showPaths(bool on)
    {
        paths = on;
        update();
    }
    void showResources(bool on)
    {
        resources = on;
        update();
    }
    void showNets(bool on)
    {
        routes = on;
        update();
    }
    std::function<void(int)> picked;
    std::function<void(QString)> describe;

  protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;

  private:
    struct Net
    {
        QString name;
        QPainterPath guide, detailed;
        QVector<int> tiles;
    };
    struct Block
    {
        QRectF box;
        QString type, label;
        int net = -1, truth = 0;
        bool active = false, relay = false;
    };
    struct Port
    {
        QPointF pos;
        QString name;
        int net;
        bool output;
    };
    struct Cell
    {
        QString name;
        QVector<QPair<QPointF, int>> sites;
    };
    QVector<Net> nets;
    QVector<Block> blocks;
    QVector<Port> ports;
    QVector<Cell> cells;
    QVector<int> tiles, owners, lutBlocks;
    QVector<QVector<int>> trackNets;
    QVector<int> origins;
    QImage atlas;
    int w = 0, h = 0, selected = -1;
    bool paths = false, resources = true, routes = true, dragging = false;
    double mag = 1;
    QPointF center, press, oldCenter;
    QPoint probe{-1, -1};
    QRectF scene() const;
    QTransform transform() const;
    int hit(QPointF p) const;
    void confine();
    void paintDetails(QPainter &p, const QTransform &tr);
};
} // namespace fabric
