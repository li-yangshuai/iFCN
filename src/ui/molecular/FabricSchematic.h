#pragma once

#include <QJsonObject>
#include <QPainterPath>
#include <QWidget>
#include <functional>

namespace fabric
{
class Schematic final : public QWidget
{
  public:
    explicit Schematic(QWidget *parent);
    void load(const QJsonObject &view);
    void select(int net);
    void fit();
    void zoom(double factor);
    std::function<void(int)> picked;
    std::function<void(QString)> describe;

  protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;

  private:
    enum Kind
    {
        Input,
        Gate,
        Output,
        Pass
    };
    struct Node
    {
        Kind kind;
        QString label, location;
        int net, truth;
        QVector<int> sources, sinks;
        QPointF pos;
        bool swapped = false;
    };
    struct Wire
    {
        QString name;
        QPainterPath path;
        QVector<QPointF> dots;
    };
    QVector<Node> nodes;
    QVector<Wire> wires;
    QRectF bounds;
    int selected = -1;
    double scale = 1;
    QPointF center, press, startCenter;
    bool dragging = false;
    QTransform transform() const;
    int hit(QPointF point, QString *tip = nullptr) const;
    void zoomAt(double factor, QPointF anchor);
};
} // namespace fabric
