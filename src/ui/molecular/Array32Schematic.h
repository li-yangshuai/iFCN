#pragma once

#include <QGraphicsView>
#include <array>

namespace ArrayUi
{
QString lutName(int bank, int site);
QString functionName(int truth);
int truthTable(const QByteArray &bits, const QString &name);
QString sourceName(int bank, int source);
QString destinationName(int bank, int destination);
int blockIndex(const QString &name);
} // namespace ArrayUi

class Array32Schematic final : public QGraphicsView
{
    Q_OBJECT
public:
    explicit Array32Schematic(QWidget *parent = nullptr);
    void setDesign(const QByteArray &bits, quint32 inputs, quint32 outputs, quint32 luts,
                   const QStringList &inputNames, const QStringList &outputNames);
    void select(int block, int output);
    void setShowAllRoutes(bool enabled);
    void fit();
    void zoom(double factor);

signals:
    void blockClicked(int index);
    void blockMenuRequested(int index, QPoint globalPos);
    void inputToggled(int number);
    void outputClicked(int number);
    void connectPins(int bank, int source, int destination);
    void hint(const QString &text);

protected:
    void drawBackground(QPainter *, const QRectF &) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;

private:
    struct Pin {
        int bank = -1;
        int lane = -1;
    };
    Pin sourceAt(QPointF pos) const;
    Pin destinationAt(QPointF pos) const;
    void finishWire(QPointF pos);
    void cancelWire();
    QByteArray configuration;
    QStringList inputNames, outputNames;
    quint32 inputs = 0, outputs = 0, levels = 0;
    std::array<std::array<int, 32>, 5> routes{};
    std::array<int, 32> truth{};
    int selected = -1, selectedOutput = -1;
    Pin wire;
    QPointF cursor;
    QPoint press;
    bool fitted = true, showAllRoutes = false;
};
