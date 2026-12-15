#include "ui/mainwindow/WindowMenuBar.h"

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
#include "ui/UiScale.h"
#include <QAbstractButton>
#include <QApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QWindow>

namespace {
enum class Command { Minimize, Maximize, Close };

class CaptionButton final : public QAbstractButton
{
public:
    CaptionButton(Command command, const QString &name, const QString &title, QWidget *parent)
        : QAbstractButton(parent), command(command)
    {
        setObjectName(name);
        setAccessibleName(title);
        setToolTip(title);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const bool close = command == Command::Close;
        if (underMouse() || isDown())
            p.fillRect(rect(), close ? QColor("#c42b1c") : UiScale::color(QColor("#dce2eb")));
        p.setRenderHint(QPainter::Antialiasing);
        const qreal side = qBound(9, height() / 3, 16);
        const QRectF box((width() - side) / 2, (height() - side) / 2, side, side);
        p.setPen(QPen(close && underMouse() ? Qt::white : palette().windowText().color(),
                      qMax(1.1, side / 10)));
        if (close) {
            p.drawLine(box.topLeft(), box.bottomRight());
            p.drawLine(box.bottomLeft(), box.topRight());
        } else if (command == Command::Minimize) {
            p.drawLine(QPointF(box.left(), box.center().y()), QPointF(box.right(), box.center().y()));
        } else if (window()->isMaximized()) {
            const qreal d = side / 4;
            p.drawRect(box.adjusted(0, d, -d, 0));
            p.drawPolyline(QPolygonF({box.topLeft() + QPointF(d, d), box.topLeft() + QPointF(d, 0),
                                      box.topRight(), box.bottomRight() - QPointF(0, d),
                                      box.bottomRight() - QPointF(d, d)}));
        } else {
            p.drawRect(box);
        }
    }

private:
    Command command;
};

// Narrow transparent grips keep resize cursors local to the frame. The
// window manager handles snapping, multi-monitor coordinates and DPI.
class ResizeGrip final : public QWidget
{
public:
    ResizeGrip(QWidget *host, Qt::Edges edges, Qt::CursorShape cursor)
        : QWidget(host), edges(edges)
    {
        setStyleSheet("background: transparent");
        setCursor(cursor);
        host->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *host, QEvent *event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::WindowStateChange
            || event->type() == QEvent::Show) {
            auto *frame = static_cast<QWidget *>(host);
            setVisible(!frame->isMaximized() && !frame->isFullScreen());
            const int w = frame->width(), h = frame->height();
            const bool horizontal = edges & (Qt::LeftEdge | Qt::RightEdge);
            const bool vertical = edges & (Qt::TopEdge | Qt::BottomEdge);
            const int grip = horizontal && vertical ? 7 : 4;
            setGeometry(edges & Qt::RightEdge ? w - grip : horizontal ? 0 : 7,
                        edges & Qt::BottomEdge ? h - grip : vertical ? 0 : 7,
                        horizontal ? grip : w - 14, vertical ? grip : h - 14);
            raise();
        }
        return false;
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) return;
        manual = !window()->windowHandle()->startSystemResize(edges);
        if (manual) {
            origin = event->globalPos();
            initial = window()->geometry();
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!manual || !(event->buttons() & Qt::LeftButton)) return;
        const QPoint delta = event->globalPos() - origin;
        const auto minimum = window()->minimumSize();
        QRect rect = initial;
        if (edges & Qt::LeftEdge)
            rect.setLeft(initial.left() + qMin(delta.x(), initial.width() - minimum.width()));
        if (edges & Qt::RightEdge)
            rect.setWidth(qMax(minimum.width(), initial.width() + delta.x()));
        if (edges & Qt::TopEdge)
            rect.setTop(initial.top() + qMin(delta.y(), initial.height() - minimum.height()));
        if (edges & Qt::BottomEdge)
            rect.setHeight(qMax(minimum.height(), initial.height() + delta.y()));
        window()->setGeometry(rect);
    }

private:
    Qt::Edges edges;
    bool manual = false;
    QRect initial;
    QPoint origin;
};
} // namespace

WindowMenuBar::WindowMenuBar(QWidget *host) : QMenuBar(host), controls(new QWidget(this))
{
    host->setWindowFlag(Qt::FramelessWindowHint);
    setNativeMenuBar(false);
    auto *row = new QHBoxLayout(controls);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    auto *minimize = new CaptionButton(Command::Minimize, "windowMinimize", tr("Minimize"), controls);
    maximize = new CaptionButton(Command::Maximize, "windowMaximize", tr("Maximize"), controls);
    auto *close = new CaptionButton(Command::Close, "windowClose", tr("Close"), controls);
    row->addWidget(minimize);
    row->addWidget(maximize);
    row->addWidget(close);
    setCornerWidget(controls, Qt::TopRightCorner);
    connect(minimize, &QAbstractButton::clicked, host, &QWidget::showMinimized);
    connect(maximize, &QAbstractButton::clicked, this, &WindowMenuBar::toggleMaximized);
    connect(close, &QAbstractButton::clicked, host, &QWidget::close);
    host->installEventFilter(this);
    new ResizeGrip(host, Qt::LeftEdge, Qt::SizeHorCursor);
    new ResizeGrip(host, Qt::RightEdge, Qt::SizeHorCursor);
    new ResizeGrip(host, Qt::TopEdge, Qt::SizeVerCursor);
    new ResizeGrip(host, Qt::BottomEdge, Qt::SizeVerCursor);
    new ResizeGrip(host, Qt::TopEdge | Qt::LeftEdge, Qt::SizeFDiagCursor);
    new ResizeGrip(host, Qt::BottomEdge | Qt::RightEdge, Qt::SizeFDiagCursor);
    new ResizeGrip(host, Qt::TopEdge | Qt::RightEdge, Qt::SizeBDiagCursor);
    new ResizeGrip(host, Qt::BottomEdge | Qt::LeftEdge, Qt::SizeBDiagCursor);
}

void WindowMenuBar::fitControls(int height, int scale)
{
    const int buttonWidth = UiScale::px(window()->width() < 700 ? 32 : 44, scale);
    controls->setFixedSize(3 * buttonWidth, height);
    for (auto *button : controls->findChildren<QAbstractButton *>())
        button->setFixedSize(buttonWidth, height);
}

void WindowMenuBar::toggleMaximized()
{
    if (window()->isMaximized()) window()->showNormal();
    else window()->showMaximized();
}

bool WindowMenuBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == window() && event->type() == QEvent::WindowStateChange) {
        const auto title = window()->isMaximized() ? tr("Restore") : tr("Maximize");
        maximize->setAccessibleName(title);
        maximize->setToolTip(title);
        maximize->update();
    }
    return QMenuBar::eventFilter(watched, event);
}

void WindowMenuBar::paintEvent(QPaintEvent *event)
{
    QMenuBar::paintEvent(event);
    if (actions().isEmpty()) return;
    const int gap = qMax(actionGeometry(actions().last()).right(), width() - controls->x()) + 16;
    const QRect space = rect().adjusted(gap, 0, -gap, 0);
    const QString title = window()->windowTitle();
    if (space.width() < fontMetrics().horizontalAdvance(title)) return;
    QPainter p(this);
    p.setPen(UiScale::color(QColor("#536074")));
    p.drawText(space, Qt::AlignCenter, title);
}

void WindowMenuBar::mousePressEvent(QMouseEvent *event)
{
    dragging = event->button() == Qt::LeftButton && !actionAt(event->pos());
    if (dragging) dragOffset = event->pos();
    else QMenuBar::mousePressEvent(event);
}

void WindowMenuBar::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton)) dragging = false;
    if (!dragging) return QMenuBar::mouseMoveEvent(event);
    if ((event->pos() - dragOffset).manhattanLength() < QApplication::startDragDistance()) return;
    if (window()->windowHandle()->startSystemMove()) dragging = false;
    else if (!window()->isMaximized()) window()->move(event->globalPos() - dragOffset);
}

void WindowMenuBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !actionAt(event->pos())) {
        dragging = false;
        toggleMaximized();
    } else {
        QMenuBar::mouseDoubleClickEvent(event);
    }
}
#endif
