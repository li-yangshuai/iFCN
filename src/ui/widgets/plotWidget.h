#pragma once

#include "WaveformData.h"
#include <QAbstractScrollArea>
#include <array>

// One coordinate system for the pinned signal columns, ruler and all traces.
class PlotWidget final : public QAbstractScrollArea
{
    Q_OBJECT
    Q_PROPERTY(int firstSample READ firstSample)
    Q_PROPERTY(int lastSample READ lastSample)
    Q_PROPERTY(int visibleTraceCount READ visibleTraceCount)
public:
    explicit PlotWidget(QWidget *parent);
    void setUiScale(int percent);
    void setData(WaveformData data);
    const WaveformData &data() const { return capture; }
    int firstSample() const { return first; }
    int lastSample() const { return last; }
    int visibleTraceCount() const;
    int currentTrace() const { return current; }
    int cursorA() const { return a; }
    int cursorB() const { return b; }
    bool hasMarker() const { return marker; }
    QString selectionText() const;

    void setCursorA(int sample);
    void setCursorB(int sample);
    void setMarker(bool on);
    void setLogic(bool on);
    void setFilter(const QString &text);
    void setTraceVisible(int index, bool visible);
    void setAllVisible(bool visible);
    void zoom(double factor, int anchor = -1);
    void pan(int direction);
    void fit();
    void jumpEdge(int direction);
    bool exportTo(const QString &path) const;

signals:
    void changed();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *event) override;
    void scrollContentsBy(int, int) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool viewportEvent(QEvent *event) override;

private:
    using Kind = WaveformTrace::Kind;
    struct Row {
        Kind kind;
        int trace;
        int count;
        int y;
        int height;
    };
    enum class Drag { None, Range, Pan, A, B, Divider, Reorder };

    int px(int value) const;
    void rebuild();
    void select(int trace);
    void setRange(int start, int span);
    void reveal(int sample);
    void refresh();
    int divider(int width) const;
    double xFor(int sample, int width) const;
    int sampleAt(int x) const;
    const Row *rowAt(int y) const;
    void draw(QPainter &painter, QSize size, int scroll, bool exporting) const;
    void drawTrace(QPainter &painter, const WaveformTrace &trace, const QRect &rect) const;

    WaveformData capture;
    QVector<Row> rows;
    std::array<bool, int(Kind::Other)+1> collapsed{};
    int first = 0, last = 0, a = 0, b = 0;
    bool marker = false, logic = false;
    int current = -1;
    int contentHeight = 0;
    QString filter;
    int uiScale = 0;
    QFont labelFont, valueFont;
    int ruler = 0, leftInset = 0, rightInset = 0;
    int valueHeight = 0;
    int labelWidth = 0; // Zero fits the signal names. Dragged widths use 100% units.
    int nameWidth = 0;
    Drag drag = Drag::None;
    QPoint press;
    int mouseX = 0, panStart = 0;
};
