#include "ui/mainwindow/WindowMenuBar.h"

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0) && !defined(Q_OS_MACOS)
#include "ui/UiScale.h"
#include <QAbstractButton>
#include <QApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QSysInfo>
#include <QTimer>
#include <QWindow>

namespace {
enum class Command { Minimize, Maximize, Close };

bool canRestore(const QWidget *frame)
{
    return frame->isMaximized() || frame->isFullScreen();
}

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
        } else if (canRestore(window())) {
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
            if (canRestore(frame) || frame->isMinimized()) {
                manual = false;
                hide();
                return false;
            }
            const int w = frame->width(), h = frame->height();
            const bool horizontal = edges & (Qt::LeftEdge | Qt::RightEdge);
            const bool vertical = edges & (Qt::TopEdge | Qt::BottomEdge);
            const int grip = horizontal && vertical ? 7 : 4;
            setGeometry(edges & Qt::RightEdge ? w - grip : horizontal ? 0 : 7,
                        edges & Qt::BottomEdge ? h - grip : vertical ? 0 : 7,
                        horizontal ? grip : w - 14, vertical ? grip : h - 14);
            // Raising all eight siblings on each resize invalidates their stacking order.
            if (isHidden() || event->type() == QEvent::Show) {
                show();
                raise();
            }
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
    connect(host, &QWidget::windowTitleChanged, this, [this] { update(); });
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
    const QSize size(3 * buttonWidth, height);
    if (controls->minimumSize() == size) return;
    controls->setFixedSize(size);
    for (auto *button : controls->findChildren<QAbstractButton *>())
        button->setFixedSize(buttonWidth, height);
}

void WindowMenuBar::toggleMaximized()
{
    auto *frame = window();
    if (frame->isFullScreen())
        frame->setWindowState(frame->windowState() & ~Qt::WindowFullScreen);
    else if (frame->isMaximized())
        frame->showNormal();
    else
        frame->showMaximized();
}

bool WindowMenuBar::needsNativeFrame(const QString &platform, const QString &kernel)
{
    // The WSL kernel remains identifiable for launches from the Windows
    // desktop where WSL_DISTRO_NAME and other shell variables may be absent.
    return platform == QStringLiteral("xcb") && kernel.contains("microsoft", Qt::CaseInsensitive);
}

bool WindowMenuBar::needsMaximizedCorrection(const QRect &client, const QRect &work)
{
    // The maximized size can arrive before the move to the screen origin.
    // Keep the native taskbar inset even at the old position. Recover only
    // an oversized surface left over from another monitor.
    constexpr int borderTolerance = 16;
    return work.isValid() && client.isValid() &&
           (client.width() > work.width() + borderTolerance ||
            client.height() > work.height() + borderTolerance);
}

void WindowMenuBar::checkMaximizedBounds()
{
    auto *frame = window();
    if (boundsCheckPending || !frame->isMaximized() || frame->isFullScreen() || frame->isMinimized()) return;
    // The compositor can deliver the new state, screen and size separately.
    // Wait until all three describe the same window before correcting it.
    boundsCheckPending = true;
    QTimer::singleShot(0, this, [this] {
        boundsCheckPending = false;
        auto *frame = window();
        auto *handle = frame->windowHandle();
        if (!handle || !handle->screen() || !frame->isMaximized() ||
            frame->isFullScreen() || frame->isMinimized()) return;
        auto *screen = handle->screen();
        QRect work = screen->availableGeometry();
        const QRect client = handle->geometry();
        if (!needsMaximizedCorrection(client, work)) return;
#ifdef Q_OS_LINUX
        // WSLg may omit the taskbar inset entirely. Only in this recovery
        // path reserve a narrow strip for the host's bottom taskbar.
        // Desktop launchers do not always inherit the shell's WSL variables.
        if (work == screen->geometry() &&
            QSysInfo::kernelVersion().contains("microsoft", Qt::CaseInsensitive))
            work.adjust(0, 0, 0, -qBound(48, work.height() / 20, 96));
#endif
        // QWidget::setGeometry clears WindowMaximized and loses the normal
        // window bounds. Adjust the native surface so Restore still works.
        handle->setGeometry(work);
    });
}

bool WindowMenuBar::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == window() && (event->type() == QEvent::WindowStateChange ||
                                event->type() == QEvent::Resize || event->type() == QEvent::Show))
        checkMaximizedBounds();
    if (watched == window() && event->type() == QEvent::WindowStateChange) {
        drag = Drag::Idle;
        const auto title = canRestore(window()) ? tr("Restore") : tr("Maximize");
        maximize->setAccessibleName(title);
        maximize->setToolTip(title);
        maximize->update();
    }
    return QMenuBar::eventFilter(watched, event);
}

void WindowMenuBar::paintEvent(QPaintEvent *event)
{
    QMenuBar::paintEvent(event);
    const auto menus = actions();
    if (menus.isEmpty()) return;
    const auto lastMenu = actionGeometry(menus.last());
    if (!lastMenu.isValid()) return;
    const QString title = window()->windowTitle();
    const int titleWidth = fontMetrics().horizontalAdvance(title);
    // Keep the title centered unless the menus or window buttons need the space.
    const int left = lastMenu.right() + 16;
    const int right = controls->x() - 16 - titleWidth;
    if (right < left) return;
    const int x = qBound(left, (width() - titleWidth) / 2, right);
    QPainter p(this);
    p.setPen(UiScale::color(QColor("#536074")));
    p.drawText(QRect(x, 0, titleWidth, height()), Qt::AlignCenter, title);
}

void WindowMenuBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !window()->isFullScreen() && !actionAt(event->pos())) {
        drag = Drag::Pending;
        dragOffset = event->pos();
    } else {
        drag = Drag::Idle;
        QMenuBar::mousePressEvent(event);
    }
}

void WindowMenuBar::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton)) drag = Drag::Idle;
    if (drag == Drag::Idle) return QMenuBar::mouseMoveEvent(event);
    if (drag == Drag::Pending) {
        if ((event->pos() - dragOffset).manhattanLength() < QApplication::startDragDistance()) return;
        if (window()->windowHandle()->startSystemMove() || window()->isMaximized()) {
            drag = Drag::Idle;
            return;
        }
        drag = Drag::Manual;
    }
    window()->move(event->globalPos() - dragOffset);
}

void WindowMenuBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !actionAt(event->pos())) {
        drag = Drag::Idle;
        toggleMaximized();
    } else {
        QMenuBar::mouseDoubleClickEvent(event);
    }
}
#endif
