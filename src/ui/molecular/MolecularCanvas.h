#pragma once

#include "molecular/MolecularDesign.h"
#include <QWidget>
#include <QIcon>

class MolecularCanvas final : public QWidget
{
    Q_OBJECT
public:
    explicit MolecularCanvas(QWidget *parent = nullptr);
    void setDesign(const mol::Design &value);
    void select(int index);
    int selected() const { return selection; }
    void fit();
    void setTool(const QString &id);
    void setGrid(bool visible);
    void setProbe(const QString &output, int row);
    void zoom(double factor);
    static QIcon preview(const mol::Tile &tile);
signals:
    void placed(QString id, QPoint origin, int replace);
    void selectionChanged(int index);
    void selectRequested();
    void deleteRequested();
    void zoomChanged(int percentage);

protected:
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;

private:
    void changeZoom(double factor, QPointF focus);
    QPoint snap(QPoint pos) const;
    int hit(QPoint pos) const;
    struct PinLabel {
        QPoint position, outward;
        QString name;
        QColor color;
    };
    QVector<PinLabel> labels;
    mol::Design design;
    QString tool;
    QString probeOutput;
    QPoint probeSite;
    QPointF center;
    QPoint offset, pointer, press;
    double scale = 13.0;
    int selection = -1;
    bool grid = true, panning = false, dragging = false, hovering = false, fitted = true;
};
