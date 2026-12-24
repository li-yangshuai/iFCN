#pragma once

#include "molecular/MolecularDesign.h"
#include "ui/PreviewMode.h"
#include <QHash>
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
    void setCellMode(bool enabled);
    bool cellMode() const { return editingCells; }
    void setPreviewMode(PreviewMode mode);
    PreviewMode previewMode() const { return previewPreference; }
    bool tileOverviewVisible() const;
    void setCellTool(const QVector<mol::Site> &sites);
    int siteAt(QPoint pos) const;
    QVector<int> cellGroup(int index) const;
    QVector<mol::Site> cellStamp(int move) const;
    bool canPlaceCells(QPoint at, const QVector<mol::Site> &stamp, int move) const;
    void setGrid(bool visible);
    void setProbe(const QString &output, int row);
    void zoom(double factor);
    static QIcon preview(const mol::Tile &tile);
    static QIcon cellIcon(const QVector<mol::Site> &sites);
signals:
    void placed(QString id, QPoint origin, int replace);
    void cellPlaced(QPoint pos, int move);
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
    bool placing() const { return !tool.isEmpty() || !brush.isEmpty(); }
    QPoint snap(QPoint pos) const;
    QRect tileForCell(QPoint site) const;
    int hit(QPoint pos) const;
    struct PinLabel {
        QPoint position, outward;
        QString name;
        QColor color;
    };
    QVector<PinLabel> labels;
    QHash<QPair<int, int>, int> positions;
    QVector<mol::Site> brush, templateWithPins;
    mol::Design design;
    QString tool;
    QString probeOutput;
    QPoint probeSite;
    QPointF center;
    QPoint offset, pointer, press;
    double scale = 13.0;
    int selection = -1;
    PreviewMode previewPreference = PreviewMode::Auto;
    bool editingCells = false;
    bool grid = true, panning = false, dragging = false, hovering = false, fitted = true;
};
