#pragma once

#include <QHash>
#include <QImage>
#include <QWidget>

namespace mol
{
struct Tile;
}

class Array32Canvas final : public QWidget
{
    Q_OBJECT
public:
    explicit Array32Canvas(QWidget *parent = nullptr);
    void setConfiguration(const QByteArray &hex);
    void setPortValues(quint32 inputs, quint32 outputs);
    void fit();
    void zoom(double factor);
    void focusBlock(int index);
    void selectBlock(int index);
    void focusBank(int bank);

signals:
    void blockSelected(int index);
    void blockClicked(int index);
    void blockMenuRequested(int index, QPoint globalPos);
    void padToggleRequested(QString name);
    void zoomChanged(int percent);

protected:
    bool event(QEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    QRectF viewport() const;
    QRectF minimap() const;
    QPointF toTile(QPointF point) const;
    int hit(QPointF point) const;
    int padAt(QPointF point) const;
    int padValue(const QString &name) const;
    void choose(int index);
    void recenter(QPointF point);
    void placeView();
    void zoomAt(double factor, QPointF point);
    void navigateMap(QPoint point);
    QString describe(QPointF point) const;
    void paintArray(QPainter &p);
    void paintLegend(QPainter &p);
    const QImage &stamp(const mol::Tile *tile);

    QImage overview;
    QHash<const mol::Tile *, QImage> stamps;
    QVector<int> states;
    QByteArray configuration;
    quint32 inputWord = 0, outputWord = 0;
    QRectF target;
    QPointF center, dragCenter;
    QPoint press;
    double scale = 1., base = 1.;
    int selected = -1, hover = -1, pixels = 0;
    bool pressed = false, dragging = false, movingMap = false;
};
