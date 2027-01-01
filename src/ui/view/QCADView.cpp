#include "QCADView.h"
#include "QCADScene.h"
#include "WheelZoom.h"
#include "ui/UiScale.h"
#include "ui/items/QCADCellItem.h"

#include "ui/mainwindow/MainWindow.h"
#include <QCursor>
#include <QResizeEvent>
#include <QGraphicsSceneMouseEvent>
#include <QCoreApplication>
#include <QPainter>
#include <QtMath>
#include <cmath>
QCADView::QCADView(QWidget *parent) : QGraphicsView(parent)
{
    setDragMode(RubberBandDrag);
    // Let the scene paint its white background and large clock maps. An opaque
    // view brush bypasses QCADScene::drawBackground entirely.
    setBackgroundBrush(QBrush(Qt::white, Qt::NoBrush));
    setMouseTracking(true);
    connect(this, &QCADView::canvasScaleChanged, this, &QCADView::updateClockHighlight);
    connect(this, &QCADView::canvasScaleChanged, this, [this] {
        if (!scene()) return;
        const bool cache = useCellCache(scene());
        if (cache == cacheCells) return;
        cacheCells = cache;
        // Only cross this boundary when the cell drawing changes detail.
        for (auto *item : scene()->items()) {
            if (item->type() == QCADCellItem::Type)
                item->setCacheMode(cache ? QGraphicsItem::DeviceCoordinateCache : QGraphicsItem::NoCache);
        }
    });
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setCacheMode(QGraphicsView::CacheNone);
    setOptimizationFlag(QGraphicsView::DontSavePainterState, true);
    setOptimizationFlag(QGraphicsView::DontAdjustForAntialiasing, true);
    setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);

    parentWindow = parent;
    setHighQualityMode(false);

    createStartPanel();
}

bool QCADView::useCellCache(const QGraphicsScene *canvas)
{
    // Tiny rectangles cost less to draw directly than to rasterize and cache
    // per cell at every zoom step. Keep pixmaps for detailed dots and panning.
    const auto views = canvas->views();
    return views.size() != 1 || views.first()->transform().m11() >= 0.8;
}

void QCADView::setDocumentTabHeight(int height)
{
    if (viewportMargins().top() != height)
        setViewportMargins(0, height, 0, 0);
}

void QCADView::setHighQualityMode(bool enabled)
{
    highQualityMode = enabled;
    setRenderHint(QPainter::Antialiasing, enabled);
    setRenderHint(QPainter::TextAntialiasing, true);
    setRenderHint(QPainter::SmoothPixmapTransform, enabled);
    setOptimizationFlag(QGraphicsView::DontSavePainterState, !enabled);
    setOptimizationFlag(QGraphicsView::DontAdjustForAntialiasing, !enabled);
    setViewportUpdateMode(enabled ? QGraphicsView::BoundingRectViewportUpdate
                                  : QGraphicsView::SmartViewportUpdate);
    viewport()->update();
}

bool QCADView::isHighQualityMode() const
{
    return highQualityMode;
}

void QCADView::setCellGridVisible(bool visible)
{
    if (cellGridVisible == visible) return;
    cellGridVisible = visible;
    updateStartPanel();
    viewport()->update();
}

void QCADView::setZonePreview(bool active, bool singleCell)
{
    cellBrush = singleCell;
    active = active || singleCell;
    placedHere = false;
    if (zonePreview == active) {
        if (active && !clockHighlight.isEmpty())
            viewport()->update(mapFromScene(clockHighlight).boundingRect().adjusted(-3, -3, 3, 3));
        updateClockHighlight();
        return;
    }
    zonePreview = active;
    clockPointer = active && viewport()->underMouse()
        ? viewport()->mapFromGlobal(QCursor::pos()) : QPoint(-1, -1);
    updateClockHighlight();
}

void QCADView::tilePlaced(const QPoint &center)
{
    // A successful click fills the zone. Avoid immediately painting the
    // collision warning over the cells that the user just placed.
    if (!clockHighlight.contains(center)) return;
    placedHere = true;
    viewport()->update(mapFromScene(clockHighlight).boundingRect().adjusted(-3, -3, 3, 3));
}

void QCADView::setClockMenuTarget(const QRectF &region)
{
    // A popup takes the mouse away from the viewport. Keep its target fixed
    // while the pointer moves between the menu rows.
    clockMenuTarget = region;
    updateClockHighlight();
}

void QCADView::updateClockHighlight()
{
    QRectF next = clockMenuTarget;
    if (next.isEmpty() && zonePreview && (!cellBrush || tileOverviewVisible()) &&
        viewport()->rect().contains(clockPointer)) {
        if (auto *canvas = qobject_cast<QCADScene *>(scene()))
            next = canvas->clockZoneRectAt(mapToScene(clockPointer));
    }
    if (next == clockHighlight) return;
    placedHere = false;
    for (const auto &zone : {clockHighlight, next}) {
        if (!zone.isEmpty())
            viewport()->update(mapFromScene(zone).boundingRect().adjusted(-3, -3, 3, 3));
    }
    clockHighlight = next;
}

bool QCADView::viewportEvent(QEvent *event)
{
    if (zonePreview && (event->type() == QEvent::Leave || event->type() == QEvent::Enter)) {
        clockPointer = event->type() == QEvent::Enter
            ? viewport()->mapFromGlobal(QCursor::pos()) : QPoint(-1, -1);
        updateClockHighlight();
    }
    return QGraphicsView::viewportEvent(event);
}

void QCADView::scrollContentsBy(int dx, int dy)
{
    QGraphicsView::scrollContentsBy(dx, dy);
    if (zonePreview) updateClockHighlight();
}

void QCADView::drawForeground(QPainter *painter, const QRectF &rect)
{
    QGraphicsView::drawForeground(painter, rect);
    auto *canvas = qobject_cast<QCADScene *>(scene());
    // Opaque gates cover the guides only inside recognized tiles.
    if (cellGridVisible && !rect.isEmpty())
        drawGrid(painter, rect);
    if (canvas && canvas->tileOverlay)
        drawTileOverview(painter, canvas, rect);
    // Other layers and opaque tile previews can cover the selected cell.
    // Keep its outline above them and out of the document's vector exports.
    if (canvas) {
        const auto selected = canvas->selectedItems();
        if (!selected.isEmpty()) {
            painter->save();
            QPen outline(Qt::red, 2);
            outline.setCosmetic(true);
            painter->setPen(outline);
            painter->setBrush(Qt::NoBrush);
            for (auto *item : selected) {
                if (item->type() != QCADCellItem::Type || !item->isVisible()) continue;
                const auto bounds = item->sceneBoundingRect();
                if (rect.intersects(bounds)) painter->drawRect(bounds.adjusted(1, 1, -1, -1));
            }
            painter->restore();
        }
    }
    if (canvas && !canvas->tileSites().isEmpty() && clockMenuTarget.isEmpty() && !clockHighlight.isEmpty()) {
        if (!placedHere) canvas->drawTilePreview(painter, clockHighlight);
    } else if (!clockHighlight.isEmpty() && (!cellBrush || !clockMenuTarget.isEmpty())) {
        painter->save();
        painter->setBrush(Qt::NoBrush);
        QPen pen(Qt::white, 4);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawRect(clockHighlight);
        pen.setColor(QColor("#007acc"));
        pen.setWidth(2);
        painter->setPen(pen);
        painter->drawRect(clockHighlight);
        painter->restore();
    }
}

void QCADView::drawGrid(QPainter *painter, const QRectF &rect) const
{
    // Cell centers snap to multiples of GRID_SIZE. Outline their boundaries
    // and emphasize every 5 x 5 clock tile, including at negative coordinates.
    // Draw in the view only, so guides never enter the document or its exports.
    const qreal scale = std::abs(painter->worldTransform().m11());
    if (scale <= 0) return;
    constexpr qreal origin = -GRID_SIZE / 2.0;
    constexpr int cellsPerZone = CLOCK_SCHEME_SIZE_5 / GRID_SIZE;
    qreal step = GRID_SIZE;
    while (step * scale < 9) step *= cellsPerZone;
    QVector<QLineF> minor, major;
    const auto lines = [&](qreal from, qreal to, bool vertical) {
        const auto first = qCeil((from - origin) / step);
        const auto last = qFloor((to - origin) / step);
        for (int i = first; i <= last; ++i) {
            const qreal pos = origin + i * step;
            auto &batch = step > GRID_SIZE || i % cellsPerZone == 0 ? major : minor;
            batch.append(vertical ? QLineF(pos, rect.top(), pos, rect.bottom())
                                  : QLineF(rect.left(), pos, rect.right(), pos));
        }
    };
    lines(rect.left(), rect.right(), true);
    lines(rect.top(), rect.bottom(), false);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setPen(QPen(QColor(58, 77, 97, 46), 0));
    painter->drawLines(minor);
    painter->setPen(QPen(QColor(40, 60, 82, 90), 0));
    painter->drawLines(major);
    painter->restore();
}

void QCADView::setEmptyStateVisible(bool visible)
{
    if (emptyStateVisible == visible) {
        return;
    }
    emptyStateVisible = visible;
    if (visible) fittedBounds = {};
    emit canvasEmptyChanged();
    updateStartPanel();
}

bool QCADView::isEmptyStateVisible() const
{
    return emptyStateVisible;
}

void QCADView::setStartPanelEnabled(bool enabled)
{
    if (startPanelEnabled == enabled) return;
    startPanelEnabled = enabled;
    updateStartPanel();
}

void QCADView::setSearchPreview(const QImage &image, const QString &caption)
{
    searchPreview = image;
    previewCaption = caption;
    viewport()->update();
}

// A transient overlay on an empty view. It never enters the editable scene,
// the undo stack, a simulation snapshot or a layout export.
void QCADView::paintEvent(QPaintEvent *event)
{
    auto *canvas = qobject_cast<QCADScene *>(scene());
    if (canvas && tileOverviewVisible())
        paintWithTiles(event, canvas);
    else
        QGraphicsView::paintEvent(event);
    if (searchPreview.isNull() || !emptyStateVisible || startPanelEnabled) return;
    QPainter painter(viewport());
    painter.setFont(UiScale::uiFont(UiScale::workspacePercent(window()->size())));
    const int line = painter.fontMetrics().height();
    const QRect area = viewport()->rect().adjusted(12, 12, -12, -line - 20);
    if (area.isEmpty()) return;
    QRect target(QPoint(), searchPreview.size().scaled(area.size(), Qt::KeepAspectRatio));
    target.moveCenter(area.center());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, searchPreview);
    painter.setPen(QColor("#405169"));
    painter.drawText(QRect(area.left(), area.bottom() + 8, area.width(), line), Qt::AlignCenter,
                     painter.fontMetrics().elidedText(previewCaption, Qt::ElideRight, area.width()));
}

void QCADView::fitLayout(const QRectF &rect)
{
    // The owner computes bounds once, including fast-rendered cells and margins.
    fittedBounds = rect;
    if (scene() && rect.isValid() && viewport()->width() > 4 && viewport()->height() > 4) {
        fitInView(rect, Qt::KeepAspectRatio);
        // Layouts near the scene origin need extra room on the left and top
        // when the viewport becomes wider or taller than the fitted design.
        ensurePanTargetVisible(rect.center());
        centerOn(rect.center());
    }
    fittedViewport = viewportTransform();
    emit canvasScaleChanged(transform().m11());
}

void QCADView::resizeEvent(QResizeEvent *event)
{
    // Check before Qt adjusts the scroll bars. Zoom, pan and explicit navigation
    // (such as centering a selected gate) all change the viewport transform.
    if (fittedBounds.isValid() && fittedViewport != viewportTransform())
        fittedBounds = {};
    // Maximizing the window can expose more space than the old scroll range
    // allows, especially after zooming near a corner. Keep the same scene
    // point under the centre even when Qt would clamp to the nearest edge.
    const auto oldSize = event->oldSize();
    const bool preserveCenter = scene() && !emptyStateVisible && !fittedBounds.isValid()
        && !oldSize.isEmpty() && !event->size().isEmpty();
    const auto center = viewportTransform().inverted().map(QPointF(oldSize.width() / 2., oldSize.height() / 2.));
    QGraphicsView::resizeEvent(event);
    if (fittedBounds.isValid()) {
        fitLayout(fittedBounds);
    } else if (preserveCenter) {
        ensurePanTargetVisible(center);
        centerOn(center);
    }
    if (zonePreview) updateClockHighlight();
    updateStartPanel();
}

void QCADView::ensurePanTargetVisible(const QPointF &targetCenter)
{
    if (scene() == nullptr || viewport() == nullptr) {
        return;
    }

    const QRectF visibleRect = mapToScene(viewport()->rect()).boundingRect();
    const QPointF currentCenter = mapToScene(viewport()->rect().center());
    const QRectF targetRect = visibleRect.translated(targetCenter - currentCenter);
    constexpr qreal kPanMargin = 800.0;
    const QRectF expandedTarget = targetRect.adjusted(-kPanMargin, -kPanMargin, kPanMargin, kPanMargin);
    const QRectF currentSceneRect = scene()->sceneRect();
    if (!currentSceneRect.contains(expandedTarget)) {
        scene()->setSceneRect(currentSceneRect.united(expandedTarget));
    }
}

void QCADView::mousePressEvent(QMouseEvent *event)
{
    if (dragMode() == QGraphicsView::ScrollHandDrag && event->button() == Qt::LeftButton) {
        handPanning = true;
        lastPanPoint = event->pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    // Pan mode disables item interaction. Forward the zone menu gesture
    // without enabling selection or starting a drag on a cell.
    if (dragMode() == ScrollHandDrag && event->button() == Qt::RightButton && scene()) {
        QGraphicsSceneMouseEvent press(QEvent::GraphicsSceneMousePress);
        press.setButton(event->button());
        press.setButtons(event->buttons());
        press.setScenePos(mapToScene(event->pos()));
        press.setScreenPos(event->globalPos());
        QCoreApplication::sendEvent(scene(), &press);
        event->accept();
        return;
    }
    QGraphicsView::mousePressEvent(event);
}

void QCADView::mouseMoveEvent(QMouseEvent *event)
{
    if (zonePreview) {
        clockPointer = event->pos();
        updateClockHighlight();
    }
    if (handPanning) {
        const QPoint delta = event->pos() - lastPanPoint;
        const QPoint viewportCenter = viewport()->rect().center();
        const QPointF targetCenter = mapToScene(viewportCenter - delta);
        ensurePanTargetVisible(targetCenter);
        centerOn(targetCenter);
        lastPanPoint = event->pos();
        event->accept();
        return;
    }

    QGraphicsView::mouseMoveEvent(event);
    // event->accept();
}

void QCADView::wheelEvent(QWheelEvent *event)
{
    const auto factor = WheelZoom::factor(*event);
    if (!viewport() || factor == 1.0) {
        event->ignore();
        return;
    }

    setCanvasScale(transform().m11() * factor, event->pos());
    event->accept();
}

qreal QCADView::minimumCanvasScale() const
{
    // A routed circuit can already fit below 5%. Keep a stable lower bound
    // after zooming in, independent of scroll range and prior wheel events.
    auto *canvas = qobject_cast<QCADScene *>(scene());
    if (!canvas) return 0.05;
    // A gate preview uses a single overview item rather than fast cell records.
    // Its extent remains stable while zooming and panning.
    const auto size = canvas->hasFastRender() ? canvas->fastRenderBounds().size()
                    : canvas->isGatePreview() ? canvas->itemsBoundingRect().size() : QSizeF();
    if (size.isEmpty()) return 0.05;
    // Keep at least a thumbnail visible even on the smallest workspace.
    return qMin<qreal>(0.05, 160.0 / qMax(size.width(), size.height()));
}

void QCADView::setCanvasScale(qreal requestedScale, QPoint viewportPos)
{
    const qreal currentScale = transform().m11();
    const qreal clampedScale = qBound(qMin(currentScale, minimumCanvasScale()), requestedScale, qreal(48.0));

    if (!qFuzzyCompare(currentScale, clampedScale)) {
        fittedBounds = {};
        // Match QGraphicsView::centerOn even on an even-sized viewport.
        const QPoint viewportCenter(viewport()->width() / 2, viewport()->height() / 2);
        const QPointF scenePosBefore = mapToScene(viewportPos);
        const QGraphicsView::ViewportAnchor oldAnchor = transformationAnchor();
        const qreal factor = clampedScale / currentScale;

        setTransformationAnchor(QGraphicsView::NoAnchor);
        scale(factor, factor);

        const QPointF scenePosAfter = mapToScene(viewportPos);
        const QPointF centerAfter = mapToScene(viewportCenter);
        const QPointF targetCenter = centerAfter + (scenePosBefore - scenePosAfter);
        ensurePanTargetVisible(targetCenter);
        centerOn(targetCenter);
        setTransformationAnchor(oldAnchor);
        emit canvasScaleChanged(transform().m11());
    }
}


void QCADView::mouseReleaseEvent(QMouseEvent *event){
    if (handPanning && event->button() == Qt::LeftButton) {
        handPanning = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }

    // Qt's rubber band only sees instantiated items. Resolve the final region
    // against the tile index once, after Qt finishes its own selection update.
    const QRect band = rubberBandRect();
    QGraphicsView::mouseReleaseEvent(event);
    if (!band.isEmpty() && event->button() == Qt::LeftButton) {
        if (auto *canvas = qobject_cast<QCADScene *>(scene()))
            canvas->selectTiledCells(mapToScene(band).boundingRect());
    }
}
