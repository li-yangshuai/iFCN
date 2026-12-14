#include "QCADView.h"
#include "ui/items/QCADCellItem.h"

#include "ui/mainwindow/MainWindow.h"
#include "ui/widgets/LayoutDialog.h"
#include <QGridLayout>
#include <QTabBar>
#include <QPushButton>
#include <QLabel>
#include <QResizeEvent>
#include <QStyle>
#include <QPainter>
#include <algorithm>
#include <cmath>
QCADView::QCADView(QWidget *parent) : QGraphicsView(parent)
{
    setDragMode(RubberBandDrag);
    setStyleSheet("QCADView { padding: 0px; border: none; background: #ffffff; }");
    setMouseTracking(true);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setCacheMode(QGraphicsView::CacheNone);
    setOptimizationFlag(QGraphicsView::DontSavePainterState, true);
    setOptimizationFlag(QGraphicsView::DontAdjustForAntialiasing, true);
    setBackgroundBrush(QColor("#FFFFFF"));
    setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);

    parentWindow = parent;
    setHighQualityMode(false);

    startPanel = new QWidget(viewport());
    startPanel->setObjectName("startPanel");
    startPanel->setStyleSheet("QWidget#startPanel, QLabel { background: white; }");
    auto *layout = new QVBoxLayout(startPanel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    auto *title = new QLabel(tr("Place & route"), startPanel);
    title->setStyleSheet("font-size: 24px; font-weight: 600; color: #142b49;");
    layout->addWidget(title, 0, Qt::AlignHCenter);
    auto *family = new QTabBar(startPanel);
    family->setObjectName("startCircuitFamily");
    family->setDrawBase(false);
    family->setExpanding(true);
    family->setUsesScrollButtons(false);
    family->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    family->setStyleSheet(QStringLiteral(
        "QTabBar { font-size: 13px; }"
        "QTabBar::tab { min-width: 88px; padding: 7px 4px; background: #f1f5f9; color: #52647a;"
        " border: 1px solid #d4dfeb; }"
        "QTabBar::tab:selected { background: #eaf2ff; border-color: #6695e5; color: #1d4ed8; }"));
    family->addTab(tr("Combinational"));
    family->addTab(tr("Sequential"));
    layout->addWidget(family);
    methodGrid = new QGridLayout;
    methodGrid->setSpacing(12);
    methodGrid->setContentsMargins(0, 12, 0, 12);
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
    connect(family, &QTabBar::currentChanged, this, [this] {
        methodGrid->invalidate();
        startPanel->layout()->invalidate();
        startPanel->layout()->activate();
        updateStartPanel();
    });
    auto *open = new QPushButton(tr("Open design…"), startPanel);
    open->setToolTip(tr("Open or drop a .v, .ifcn or .qca file"));
    open->setCursor(Qt::PointingHandCursor);
    open->setStyleSheet("QPushButton { color: #1d4ed8; font-weight: 600; }");
    connect(open, &QPushButton::clicked, this, &QCADView::openRequested);
    layout->addWidget(open, 0, Qt::AlignHCenter);
    updateStartPanel();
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

void QCADView::setEmptyStateVisible(bool visible)
{
    if (emptyStateVisible == visible) {
        return;
    }
    emptyStateVisible = visible;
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

void QCADView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    updateStartPanel();
}

void QCADView::updateStartPanel()
{
    if (!startPanel) return;
    if (!emptyStateVisible || !startPanelEnabled) {
        startPanel->hide();
        return;
    }
    const int available = viewport()->width() - 16;
    const int count = available >= 640 ? 2 : 1;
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
        const int spacing = columns == 1 ? 6 : 12;
        methodGrid->setVerticalSpacing(spacing);
        methodGrid->setContentsMargins(0, spacing, 0, spacing);
    }
    const bool compact = columns == 1 && (available < 316 || viewport()->height() < 536);
    if (startPanel->property("compact").toBool() != compact) {
        startPanel->setProperty("compact", compact);
        for (int i = 0; i < methodGrid->count(); ++i) {
            auto *button = methodGrid->itemAt(i)->widget();
            button->findChild<QLabel *>("methodIcon")->setVisible(!compact);
            button->layout()->setContentsMargins(compact ? QMargins(10, 6, 10, 6) : QMargins(14, 12, 14, 12));
            button->setProperty("compact", compact);
            button->style()->unpolish(button);
            button->style()->polish(button);
            auto *label = button->findChild<QLabel *>("methodTitle");
            label->style()->unpolish(label);
            label->style()->polish(label);
            button->updateGeometry();
        }
        methodGrid->invalidate();
        startPanel->layout()->invalidate();
        startPanel->layout()->activate();
    }
    const int width = qMin(available, columns == 2 ? 664 : 326);
    const int height = startPanel->minimumSizeHint().height();
    if (width < startPanel->minimumSizeHint().width() || height > viewport()->height() - 8) {
        startPanel->hide();
        return;
    }
    startPanel->setGeometry((viewport()->width() - width) / 2,
                            (viewport()->height() - height) / 2, width, height);
    startPanel->show();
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
