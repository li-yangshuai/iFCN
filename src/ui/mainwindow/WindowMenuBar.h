#pragma once

#include <QMenuBar>

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
class QAbstractButton;
// The desktop menu doubles as the title bar. macOS keeps its native menu.
class WindowMenuBar final : public QMenuBar
{
public:
    explicit WindowMenuBar(QWidget *host);
    void fitControls(int height, int scale);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    void toggleMaximized();
    QWidget *controls;
    QAbstractButton *maximize;
    QPoint dragOffset;
    bool dragging = false;
};
#endif
