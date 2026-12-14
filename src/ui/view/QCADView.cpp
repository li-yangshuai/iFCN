#include "QCADView.h"
#include "ui/UiScale.h"
#include "ui/items/QCADCellItem.h"

#include "ui/mainwindow/MainWindow.h"
#include "ui/widgets/LayoutDialog.h"
#include <QGridLayout>
#include <QTabBar>
#include <QPushButton>
#include <QLabel>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStyle>
#include <QPainter>
#include <QtMath>
#include <algorithm>
#include <cmath>
QCADView::QCADView(QWidget *parent) : QGraphicsView(parent)
{
    setDragMode(RubberBandDrag);
    // Let the scene paint its white background and large clock maps. An opaque
    // view brush bypasses QCADScene::drawBackground entirely.
    setBackgroundBrush(QBrush(Qt::white, Qt::NoBrush));
    setMouseTracking(true);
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

    startScroll = new QScrollArea(viewport());
    startScroll->setFrameShape(QFrame::NoFrame);
    startScroll->setAlignment(Qt::AlignCenter);
    startPanel = new QWidget;
    startPanel->setObjectName("startPanel");
    auto *layout = new QVBoxLayout(startPanel);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *title = new QLabel(tr("Place & route"), startPanel);
    title->setObjectName("startTitle");
    layout->addWidget(title, 0, Qt::AlignHCenter);
    auto *family = new QTabBar(startPanel);
    family->setObjectName("startCircuitFamily");
    family->setDrawBase(false);
    family->setExpanding(true);
    family->setUsesScrollButtons(false);
    family->addTab(tr("Combinational"));
    family->addTab(tr("Sequential"));
    layout->addWidget(family);
    methodGrid = new QGridLayout;
    methodGrid->setColumnStretch(0, 1);
    layout->addLayout(methodGrid);
    for (const auto method : LayoutMethods::all) {
        auto *choice = LayoutMethods::button(method, startPanel);
        const bool sequential = method == LayoutMethod::RegisterCut || method == LayoutMethod::CyclicFeedback;
        choice->setVisible(!sequential);
        connect(family, &QTabBar::currentChanged, choice, [choice, sequential](int index) {
            choice->setVisible(sequential == (index == 1));
        });
        methodGrid->addWidget(choice);
        connect(choice, &QPushButton::clicked, this, [this, method] { emit layoutRequested(method); });
    }
    connect(family, &QTabBar::currentChanged, this, &QCADView::updateStartPanel);
    auto *open = new QPushButton(tr("Open design…"), startPanel);
    open->setObjectName("openDesign");
    open->setToolTip(tr("Open or drop a .v, .ifcn or .qca file"));
    open->setCursor(Qt::PointingHandCursor);
    connect(open, &QPushButton::clicked, this, &QCADView::openRequested);
    layout->addWidget(open, 0, Qt::AlignHCenter);
    startScroll->setWidget(startPanel);
    UiScale::onChanged(this, [this] {
        setStyleSheet(UiScale::style(
            "QCADView { padding: 0; border: none; background: white; }"
            "QScrollArea, QScrollArea QWidget#qt_scrollarea_viewport, QWidget#startPanel {"
            " padding: 0; border: none; background: #ffffff; }"));
        startScale = 0;
        updateStartPanel();
    });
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

void QCADView::drawForeground(QPainter *painter, const QRectF &rect)
{
    QGraphicsView::drawForeground(painter, rect);
    if (!cellGridVisible || rect.isEmpty()) return;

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
    updateStartPanel();
}

bool QCADView::isEmptyStateVisible() const
{
    return emptyStateVisible;
}

void QCADView::setStartPanelEnabled(bool enabled)
{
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
    QGraphicsView::paintEvent(event);
    if (searchPreview.isNull() || !emptyStateVisible || startPanelEnabled) return;
    QPainter painter(viewport());
    painter.setFont(UiScale::uiFont(UiScale::workspacePercent(window()->width())));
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
}

void QCADView::resizeEvent(QResizeEvent *event)
{
    // Check before Qt adjusts the scroll bars. Zoom, pan and explicit navigation
    // (such as centering a selected gate) all change the viewport transform.
    if (fittedBounds.isValid() && fittedViewport != viewportTransform())
        fittedBounds = {};
    QGraphicsView::resizeEvent(event);
    if (fittedBounds.isValid()) fitLayout(fittedBounds);
    updateStartPanel();
}

void QCADView::updateStartPanel()
{
    if (!startPanel) return;
    if (!emptyStateVisible || !startPanelEnabled || cellGridVisible) {
        startScroll->hide();
        return;
    }
    const int scale = UiScale::workspacePercent(window()->width());
    const auto px = [scale](int value) { return UiScale::px(value, scale); };
    if (scale != startScale) {
        startScale = scale;
        startPanel->setFont(UiScale::uiFont(scale));
        startPanel->setStyleSheet(UiScale::style(
            "QLabel#startTitle { background: transparent; font-size: 22px; font-weight: 600; color: #142b49; }"
            "QTabBar { font-size: 13px; background: transparent; }"
            "QTabBar::tab { min-width: 0; padding: 6px 5px; background: #f1f5f9; color: #52647a;"
            " border: 1px solid #d4dfeb; }"
            "QTabBar::tab:selected { background: @primary; border-color: @primary; color: white; }"
            "QPushButton#openDesign { color: #1d4ed8; font-weight: 600; font-size: 15px;"
            " padding: 3px 9px; min-height: 18px; }", scale));
        startPanel->layout()->setSpacing(px(8));
        methodGrid->setSpacing(px(8));
        methodGrid->setContentsMargins(0, px(4), 0, px(4));
        for (int i = 0; i < methodGrid->count(); ++i)
            LayoutMethods::scaleCard(methodGrid->itemAt(i)->widget(), LayoutMethods::all.at(i), scale);
    }
    startScroll->setGeometry(viewport()->rect());
    // Reserve room for a scrollbar so showing it cannot trigger another reflow.
    const int available = viewport()->width() - px(12)
                          - style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    const bool compact = available < px(248);
    int cardWidth = px(248);
    for (int i = 0; i < methodGrid->count(); ++i) {
        auto *card = methodGrid->itemAt(i)->widget();
        cardWidth = qMax(cardWidth, LayoutMethods::arrangeCard(card, compact));
    }
    const int count = available >= 2 * cardWidth + methodGrid->horizontalSpacing() ? 2 : 1;
    if (columns != count) {
        columns = count;
        QList<QWidget *> buttons;
        while (auto *item = methodGrid->takeAt(0)) {
            buttons.append(item->widget());
            delete item;
        }
        // Read left to right in publication order. Start each family on a
        // fresh row and let its last button fill any unoccupied columns.
        int index = 0, row = 0;
        const auto addFamily = [&](int size) {
            for (int i = 0; i < size; ++i) {
                const int col = i % columns;
                const int span = i + 1 == size ? columns - col : 1;
                methodGrid->addWidget(buttons.at(index++), row + i / columns, col, 1, span);
            }
            row += (size + columns - 1) / columns;
        };
        addFamily(LayoutMethods::combinational.size());
        addFamily(LayoutMethods::sequential.size());
        methodGrid->setColumnStretch(1, columns == 2 ? 1 : 0);
    }
    methodGrid->invalidate();
    startPanel->layout()->activate();
    const int width = qMin(available, columns == 2 ? px(604) : px(312));
    const auto minimum = startPanel->minimumSizeHint();
    startPanel->resize(qMax(width, minimum.width()), minimum.height());
    startScroll->show();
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

    // qDebug() << event->pos().x() << "====" << event->pos().y() << "\n";
    // qDebug() << map
    // // QStandardItem* item = static_cast<MainWindow *>(parentWindow)->layerComboBox->GetSelItem();  
    // if (nullptr == item) 
    //     return; 

    // if(item->checkState() == Qt::Checked)
    // {
    //     int layerIdx = static_cast<MainWindow *>(parentWindow)->layerComboBox->currentIndex();
    //     //qDebug() << tr("idx:") << idx;
    //     int clockIdx = static_cast<MainWindow *>(parentWindow)->clockComboBox->currentIndex();

    //     QPoint scenePoint = mapToScene(event->pos()).toPoint();
    //     QCADCellItem *cellItem = new QCADCellItem(scenePoint.x(), scenePoint.y(), layerIdx, clockIdx);
    //     cellItem->setPos(simon::x(*cellItem), simon::y(*cellItem));     //在scene层添加
    //     cellItem->setZValue(layerIdx);     //由layerComboBox的索引号决定

    //     //qDebug() << static_cast<MainWindow *>(parentWindow)->layers.size();
    //     //qDebug() << static_cast<MainWindow *>(parentWindow)->gridGroup->childItems().size();
    //     static_cast<MainWindow *>(parentWindow)->layers[layerIdx]->addToGroup(cellItem);
    //     static_cast<MainWindow *>(parentWindow)->setDirty(true);
    //     //qDebug() << cellItem << tr("zValue:") << cellItem->zValue();
    //     //qDebug() << static_cast<MainWindow *>(parentWindow)->layers[0]->scene();
    //     //qDebug() << scene();
    //     //qDebug() << cellItem->zValue();
    //     //qDebug() << parentWindow << static_cast<MainWindow *>(parentWindow)->layers[0]->childItems().size();

    //     //scene()->addItem(cellItem);   //已经通过layers添加入scene了，不用再添加
    //     //qDebug() << scene()->items().size();
    // }

    QGraphicsView::mousePressEvent(event);
    // event->accept();
}

void QCADView::mouseMoveEvent(QMouseEvent *event)
{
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
    if (viewport() == nullptr) {
        event->ignore();
        return;
    }

    const QPoint angleDelta = event->angleDelta();
    const QPoint pixelDelta = event->pixelDelta();

    qreal zoomSteps = 0.0;
    if (!angleDelta.isNull()) {
        zoomSteps = angleDelta.y() / 120.0;
    } else if (!pixelDelta.isNull()) {
        zoomSteps = pixelDelta.y() / 120.0;
    }

    if (qFuzzyIsNull(zoomSteps)) {
        event->ignore();
        return;
    }

    constexpr qreal kZoomBase = 1.08;
    constexpr qreal kMinScale = 0.05;
    constexpr qreal kMaxScale = 48.0;

    const qreal currentScale = transform().m11();
    zoomSteps = std::clamp(zoomSteps, -3.0, 3.0);
    const qreal requestedScale = currentScale * std::pow(kZoomBase, zoomSteps);
    const qreal clampedScale = std::clamp(requestedScale, kMinScale, kMaxScale);

    if (!qFuzzyCompare(currentScale, clampedScale)) {
        const QPoint viewportPos = event->pos();
        const QPoint viewportCenter = viewport()->rect().center();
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
    }

    event->accept();
}


void QCADView::mouseReleaseEvent(QMouseEvent *event){
    if (handPanning && event->button() == Qt::LeftButton) {
        handPanning = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }

    QGraphicsView::mouseReleaseEvent(event);
}
