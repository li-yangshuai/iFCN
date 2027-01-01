#include "QCADCellItem.h"
#include "ui/items/QCAPalette.h"
#include <QGraphicsEffect>
#include <QPainter>
#include <QRectF>
#include <QPen>
#include <QString>
#include <QDebug>
#include "ui/view/QCADScene.h"
#include "ui/view/QCADView.h"
#include "ui/mainwindow/MainWindow.h"

namespace {
std::shared_ptr<const QCACell> importedModel(const QCACell &cell)
{
    // QCADesigner stores dots in world coordinates. Normalize once on import
    // so moving or pasting a cell only changes its center.
    auto model = std::make_shared<QCACell>(cell);
    for (auto &dot : model->dots) {
        dot.x -= cell.x;
        dot.y -= cell.y;
    }
    return model;
}
constexpr qreal kCellLabelOffsetX = 12.0;
constexpr qreal kCellLabelOffsetY = -5.0;
constexpr int kCellLabelPointSize = 7;
constexpr qreal kCellLabelMinLod = 0.45;

void initializeFixedCell(QCACell &cell, CellType type)
{
    const bool high = type == CellType::FixedCell_1;
    cell.function = FCNCellFunction::FIXED;
    cell.name = high ? "1.00" : "-1.00";
    cell.polarization = high ? 1.0 : -1.0;
    simon::update_cell_polarization(cell, cell.polarization);
}

// A paint effect expands the repaint area without changing a movable label's
// scene coordinates, collision bounds, fit-to-view bounds or exported size.
class CellLabelEffect final : public QGraphicsEffect
{
public:
    explicit CellLabelEffect(QGraphicsSimpleTextItem *item) : label(item) {}

    QRectF boundingRectFor(const QRectF &rect) const override
    {
        const qreal dx = rect.width() * (QCADScene::MaxCellLabelScale - 1);
        const qreal dy = rect.height() * (QCADScene::MaxCellLabelScale - 1);
        return rect.adjusted(-dx, -dy, dx, dy);
    }

    void draw(QPainter *painter) override
    {
        const auto *scene = qobject_cast<QCADScene *>(label->scene());
        const auto *owner = label->parentItem();
        if (scene && owner && ((scene->isExportRenderMode() && owner->data(QCADScene::FastLayerRole).isValid()) ||
                               scene->coveredByTile(owner->scenePos()))) return;
        const qreal lod = QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
        qreal scale = scene ? scene->cellLabelScale(lod) : 1.0;
        if (scale <= 1.0) {
            drawSource(painter);
            return;
        }

        // Grow away from the cell, including labels placed above or to its left.
        const QRectF bounds = label->boundingRect();
        const QPointF anchor(qBound(bounds.left(), -label->x(), bounds.right()),
                             qBound(bounds.top(), -label->y(), bounds.bottom()));
        QTransform transform;
        transform.translate(anchor.x(), anchor.y()).scale(scale, scale).translate(-anchor.x(), -anchor.y());
        const QRectF expanded = label->mapRectToScene(transform.mapRect(bounds));
        for (const auto *other : scene->items(expanded, Qt::IntersectsItemBoundingRect)) {
            if (other == label || other == label->parentItem()) continue;
            if (other->type() != QCADCellItem::Type && other->type() != QGraphicsSimpleTextItem::Type) continue;
            const QRectF obstacle = label->mapRectFromScene(other->sceneBoundingRect()).adjusted(-1, -1, 1, 1);
            // Reduce the magnification only as far as the nearest obstacle.
            const auto clearance = [](qreal edge, qreal distance) {
                return distance > 0 ? edge / distance : 0.0;
            };
            const qreal x = qMax(clearance(anchor.x() - obstacle.right(), anchor.x() - bounds.left()),
                                 clearance(obstacle.left() - anchor.x(), bounds.right() - anchor.x()));
            const qreal y = qMax(clearance(anchor.y() - obstacle.bottom(), anchor.y() - bounds.top()),
                                 clearance(obstacle.top() - anchor.y(), bounds.bottom() - anchor.y()));
            scale = qBound<qreal>(1.0, qMax(x, y), scale);
        }
        painter->save();
        painter->translate(anchor);
        painter->scale(scale, scale);
        painter->translate(-anchor);
        // drawSource restores Qt's original scene transform. Paint the text
        // directly here so the glyphs use the adjusted scale.
        QStyleOptionGraphicsItem option;
        label->paint(painter, &option, nullptr);
        painter->restore();
    }

private:
    QGraphicsSimpleTextItem *label;
};

// Record a single edit on release. Automatic label placement also calls
// setPos(), so position-change notifications alone are not user edits.
class CellNameLabel final : public QGraphicsSimpleTextItem
{
public:
    using QGraphicsSimpleTextItem::QGraphicsSimpleTextItem;

    void mousePressEvent(QGraphicsSceneMouseEvent *event) override
    {
        start = pos();
        QGraphicsSimpleTextItem::mousePressEvent(event);
    }

    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override
    {
        QGraphicsSimpleTextItem::mouseReleaseEvent(event);
        auto *canvas = qobject_cast<QCADScene *>(scene());
        if (!canvas || pos() == start) return;
        auto *cell = static_cast<QCADCellItem *>(parentItem());
        cell->setLabelShift(pos() - QPointF(kCellLabelOffsetX, kCellLabelOffsetY));
        canvas->commitLabelMove(*cell);
    }

private:
    QPointF start;
};

void configureCellNameLabel(QGraphicsSimpleTextItem *label, const QString &text)
{
    if (label == nullptr) {
        return;
    }
    label->setText(text);
    label->setZValue(10);
    QFont font = label->font();
    font.setPointSize(kCellLabelPointSize);
    label->setFont(font);
    label->setBrush(QBrush(Qt::black));
    label->setFlag(QGraphicsItem::ItemIsMovable, true);
}
}

QDataStream &operator<<(QDataStream &out, const QCADCellItem &cellItem)
{
    out << QString("name:") << &simon::name(cellItem)
        << QString("x:") << simon::x(cellItem) 
        << QString("y:") << simon::y(cellItem) 
        << QString("width:") << simon::width(cellItem) 
        << QString("height:") << simon::height(cellItem) 
        << QString("polarization:") << simon::polarization(cellItem) 
        << QString("function:") << static_cast<qint32>(simon::function(cellItem)) 
        << QString("timezone:") << static_cast<qint32>(simon::timezone(cellItem)) 
        << QString("layer_index:") << static_cast<qint32>(simon::layer_index(cellItem))
        << QString("cellMode:") << &simon::cellMode(cellItem);

    foreach(auto &dot, simon::dots(cellItem))
    {
        out << QString("x:") << simon::x(dot) 
            << QString("y:") << simon::y(dot) 
            << QString("diameter:") << simon::diameter(dot) 
            << QString("charge:") << simon::charge(dot) 
            << QString("spin:") << simon::spin(dot) 
            << QString("potential:") << simon::potential(dot); 
    }
    return out;
}


QCADCellItem::QCADCellItem(CellType _qcaCellType) : myCellType(_qcaCellType)
{
    nameLabel = nullptr;
    dots = simon::default_dot_offsets();

    // 设置逻辑类型
    switch (_qcaCellType) {
        case CellType::InputCell:
            simon::function(*this) = FCNCellFunction::INPUT;
            simon::cellMode(*this) = QCACellMode::NORMAL;
            simon::name(*this) = ""; // 可后续更新
            break;
        case CellType::OutputCell:
            simon::function(*this) = FCNCellFunction::OUTPUT;
            simon::cellMode(*this) = QCACellMode::NORMAL;
            simon::name(*this) = "";
            break;
        case CellType::FixedCell_0:
        case CellType::FixedCell_1:
            initializeFixedCell(*this, _qcaCellType);
            break;
        case CellType::VerticalCell:
            simon::function(*this) = FCNCellFunction::NORMAL;
            simon::cellMode(*this) = QCACellMode::VERTICAL;
            break;
        case CellType::CrossoverCell:
            simon::function(*this) = FCNCellFunction::NORMAL;
            simon::cellMode(*this) = QCACellMode::CROSSOVER;
            break;
        default:
            simon::function(*this) = FCNCellFunction::NORMAL;
            simon::cellMode(*this) = QCACellMode::NORMAL;
            break;
    }

    setFlags(ItemIsSelectable | ItemIsFocusable);
    setFlag(ItemSendsGeometryChanges);
    setFlag(ItemUsesExtendedStyleOption);
}



QPixmap QCADCellItem::image(int _clockIdx) {
    constexpr int iconScale = 6;
    QPixmap pixmap(20 * iconScale, 20 * iconScale);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(iconScale, iconScale);
    painter.setPen(QPen(Qt::black,1,Qt::SolidLine,Qt::SquareCap,Qt::MiterJoin));
    painter.translate(10, 10);
    const QColor cellColor = qca_palette::cell(_clockIdx);
    switch (getCellType()) {
        case CellType::NormalCell : drawNormalCell(&painter, cellColor); break;
        case CellType::InputCell : drawNormalCell(&painter, INPUT_COLOR); break;
        case CellType::OutputCell : drawNormalCell(&painter, OUTPUT_COLOR); break;
        case CellType::FixedCell_0:
        case CellType::FixedCell_1:
            drawFixedCell(&painter, QRectF(-width/2, -height/2, width, height), getCellType(), this);
            break;
        case CellType::VerticalCell : drawHoleCell(&painter, cellColor); break;
        case CellType::CrossoverCell : drawCrossoverCell(&painter, cellColor); break;
        default: break;
    }
    return pixmap;
}


// QCADCellItem::QCADCellItem(){
//     simon::x(dots[0]) =  4.5;
//     simon::y(dots[0]) = -4.5;
//     simon::x(dots[1]) =  4.5;
//     simon::y(dots[1]) =  4.5;
//     simon::x(dots[2]) = -4.5;
//     simon::y(dots[2]) =  4.5;
//     simon::x(dots[3]) = -4.5;
//     simon::y(dots[3]) = -4.5;


//     setFlags(ItemIsSelectable | ItemIsFocusable);
//     setFlag(ItemSendsGeometryChanges);
//     setAcceptHoverEvents(true);
// }

CellType QCADCellItem::getCellType() const {
    auto func = simon::function(*this);
    auto mode = simon::cellMode(*this);

    if (func == FCNCellFunction::INPUT)
        return CellType::InputCell;
    else if (func == FCNCellFunction::OUTPUT)
        return CellType::OutputCell;
    else if (func == FCNCellFunction::FIXED) {
        // Clipboard and undo use the cell type. Imported labels can be arbitrary.
        return dots[0].charge > dots[1].charge ? CellType::FixedCell_1 : CellType::FixedCell_0;
    } else if (mode == QCACellMode::CROSSOVER)
        return CellType::CrossoverCell;
    else if (mode == QCACellMode::VERTICAL)
        return CellType::VerticalCell;
    else
        return CellType::NormalCell;
}

QCADCellItem::QCADCellItem(double mousePointX, double mousePointY, int layerIdx,
                           int clockIdx, CellType _qcaCellType, QString _name,
                           std::shared_ptr<const QCACell> source)
    : importedCell(std::move(source))
{
    nameLabel = nullptr;
    myCellType = _qcaCellType;
    simon::x(*this) = mousePointX;
    simon::y(*this) = mousePointY;
    simon::timezone(*this) = clockIdx; 
    simon::layer_index(*this) = layerIdx; 

    setFlags(ItemIsSelectable | ItemIsFocusable);
    setFlag(ItemSendsGeometryChanges);
    setFlag(ItemUsesExtendedStyleOption);
    if (importedCell) {
        const auto &cell = *importedCell;
        width = cell.width;
        height = cell.height;
        dot_diameter = cell.dot_diameter;
        polarization = cell.polarization;
        function = cell.function;
        cellMode = cell.cellMode;
        dots = cell.dots;
        myCellType = getCellType();
        simon::name(*this) = _name.toStdString();
        if (myCellType == CellType::InputCell || myCellType == CellType::OutputCell)
            IOName = _name;
        createNameLabel(_name);
        return;
    }
    dots = simon::default_dot_offsets();

    switch (myCellType)
    {
        case CellType::NormalCell:
            simon::name(*this) = "";
            simon::function(*this) = FCNCellFunction::NORMAL;
            simon::cellMode(*this) = QCACellMode::NORMAL;
            break;
        case CellType::InputCell:{
            IOName = _name;
            createNameLabel(_name);

            // 如果需要改变颜色
            // nameLabel->setBrush(QBrush(Qt::red));  // 设置文本颜色为红色

            simon::name(*this) = _name.toStdString();
            simon::function(*this) = FCNCellFunction::INPUT;
            simon::cellMode(*this) = QCACellMode::NORMAL;
            break;
        }
        case CellType::OutputCell:{
            IOName = _name;
            createNameLabel(_name);
            // 如果需要改变颜色
            // nameLabel->setBrush(QBrush(Qt::red));  // 设置文本颜色为红色
            simon::name(*this) = _name.toStdString();
            simon::function(*this) = FCNCellFunction::OUTPUT;
            simon::cellMode(*this) = QCACellMode::NORMAL;
            break;
        }
        case CellType::FixedCell_0:
        case CellType::FixedCell_1:
            initializeFixedCell(*this, myCellType);
            createNameLabel(QString::fromStdString(simon::name(*this)));
            break;
        case CellType::VerticalCell:
            simon::name(*this) = "";
            simon::function(*this) = FCNCellFunction::NORMAL;
            simon::cellMode(*this) = QCACellMode::VERTICAL;
            break;
        case CellType::CrossoverCell:
            simon::name(*this) = "";
            simon::function(*this) = FCNCellFunction::NORMAL;
            simon::cellMode(*this) = QCACellMode::CROSSOVER;
            break;
        default:
            simon::name(*this) = "";
            simon::function(*this) = FCNCellFunction::NORMAL;
            simon::cellMode(*this) = QCACellMode::NORMAL;
            break;
    }
}

QCADCellItem::QCADCellItem(const QCACell &cell)
    : QCADCellItem(cell.x, cell.y, cell.layer_index, cell.timezone, CellType::NormalCell,
                   QString::fromStdString(cell.name), importedModel(cell))
{
}

QCADCellItem::QCADCellItem(const QCALayer &layer, std::size_t index)
    : QCADCellItem(layer.cells.at(index))
{
    if (!nameLabel) return;
    const auto it = layer.labelOffsets.find(index);
    if (it != layer.labelOffsets.end())
        setLabelShift(QPointF(it->second.first, it->second.second) - qcaLabelOrigin());
}

void QCADCellItem::setLabelShift(QPointF shift)
{
    manualLabelShift = shift;
    if (nameLabel) nameLabel->setPos(QPointF(kCellLabelOffsetX, kCellLabelOffsetY) + shift);
}

QRectF QCADCellItem::boundingRect() const 
{
    QRectF bounds(-width / 2, -height / 2, width, height);
    if (importedCell) {
        for (const auto &dot : dots) {
            const double r = dot.diameter / 2;
            bounds = bounds.united(QRectF(dot.x - r, dot.y - r, dot.diameter, dot.diameter));
        }
    }
    return bounds.adjusted(-1, -1, 1, 1);
}

void QCADCellItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget)
{
    Q_UNUSED(widget);

    // During export the scene paints the mapped layers from their records.
    const auto *canvas = qobject_cast<QCADScene *>(scene());
    if (canvas && canvas->isExportRenderMode() && data(QCADScene::FastLayerRole).isValid()) return;

    const qreal lod = QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
    const bool isFixed = simon::function(*this) == FCNCellFunction::FIXED;
    const bool isCrossover = simon::cellMode(*this) == QCACellMode::CROSSOVER;
    const bool isVertical = simon::cellMode(*this) == QCACellMode::VERTICAL;
    if (nameLabel != nullptr) {
        const bool showLabel = lod >= kCellLabelMinLod;
        if (nameLabel->isVisible() != showLabel) {
            nameLabel->setVisible(showLabel);
        }
    }

    const bool selected = option->state.testFlag(QStyle::State_Selected) &&
                          (!canvas || !canvas->isExportRenderMode());
    if (isFixed) {
        drawFixedCell(painter, QRectF(-width/2, -height/2, width, height), getCellType(), this, selected);
        return;
    }
    static const QColor input(INPUT_COLOR), output(OUTPUT_COLOR);
    const auto role = simon::function(*this);
    const QColor color = selected ? QColor(Qt::red)
                       : role == FCNCellFunction::INPUT ? input
                       : role == FCNCellFunction::OUTPUT ? output
                       : qca_palette::cell(simon::timezone(*this));

    if (lod < 0.45) {
        painter->setBrush(color);
        painter->drawRect(QRectF(-width / 2, -height / 2, width, height));
        return;
    }

    if (lod < 0.8) {
        painter->setBrush(color);
        painter->drawRect(QRectF(-width / 2, -height / 2, width, height));
        if (isCrossover) {
            painter->drawLine(QPointF(-width / 2, -height / 2), QPointF(width / 2, height / 2));
            painter->drawLine(QPointF(-width / 2, height / 2), QPointF(width / 2, -height / 2));
        } else if (isVertical) {
            painter->drawEllipse(QPointF(0, 0), width / 2, height / 2);
        }
        return;
    }

    if (isCrossover) {
        drawCrossoverCell(painter, color);
        return;
    }
    if (isVertical) {
        drawHoleCell(painter, color);
        return;
    }
    drawNormalCell(painter, color);
}

void QCADCellItem::drawNormalCell(QPainter* painter, QColor _color){
    painter->setBrush(QColor(_color));
    painter->drawRect(QRectF(-width / 2, -height / 2, width, height));
    for (const auto &dot : dots)
        painter->drawEllipse(QPointF(dot.x, dot.y), dot.diameter / 2, dot.diameter / 2);
}

void QCADCellItem::drawFixedCell(QPainter *painter, const QRectF &body, CellType type,
                                 const QCACell *model, bool selected)
{
    const qreal unit = body.width() / 18.0;
    const qreal pixels = QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->deviceTransform())
                         * body.width();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(selected ? Qt::red : Qt::black, unit * (selected ? 2 : 1),
                         Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    painter->setBrush(Qt::white);
    painter->drawRect(body);
    painter->setPen(QPen(Qt::black, unit));
    // QCADesigner orders dots clockwise from top right. Keep the occupied
    // diagonal legible when the hollow dots would collapse to solid pixels.
    static const QPointF offsets[] = {{4.5, -4.5}, {4.5, 4.5}, {-4.5, 4.5}, {-4.5, -4.5}};
    for (int i = 0; i < 4; ++i) {
        const bool occupied = (i % 2 == 0) == (type == CellType::FixedCell_1);
        if (!occupied && pixels < 12.0)
            continue;
        const QPointF offset = model ? QPointF(model->dots[i].x, model->dots[i].y) : offsets[i] * unit;
        const qreal radius = model ? model->dots[i].diameter / 2 : 2.5 * unit;
        painter->setBrush(occupied ? Qt::black : Qt::white);
        painter->drawEllipse(body.center() + offset, radius, radius);
    }
    painter->restore();
}

void QCADCellItem::drawHoleCell(QPainter* painter, QColor _color){
    painter->setBrush(QBrush(QColor(_color)));
    painter->drawRect(QRectF(-width / 2, -height / 2, width, height));
    painter->drawEllipse(QPointF(0, 0) , width/2, height/2);
}

void QCADCellItem::drawCrossoverCell(QPainter* painter, QColor _color){
    painter->setBrush(QBrush(_color));
    painter->drawRect(QRectF(-width / 2, -height / 2, width, height));
    painter->drawLine(QPointF(simon::x(dots[0]), simon::y(dots[0])), QPointF(simon::x(dots[2]), simon::y(dots[2])));
    painter->drawLine(QPointF(simon::x(dots[1]), simon::y(dots[1])), QPointF(simon::x(dots[3]), simon::y(dots[3])));
}

void QCADCellItem::mousePressEvent(QGraphicsSceneMouseEvent *event) {

    QGraphicsItem::mousePressEvent(event);
}


void QCADCellItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)  {

    QGraphicsItem::mouseReleaseEvent(event);
}

void QCADCellItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) {
    // qDebug() << "QCADCellItem::mouseDoubleClickEvent";

    if (getCellType() == CellType::InputCell || getCellType() == CellType::OutputCell) {
        QString oldName = QString::fromStdString(simon::name(*this));
        QWidget *parentWindow = nullptr;
        if (scene() != nullptr) {
            const QList<QGraphicsView*> views = scene()->views();
            if (!views.isEmpty()) {
                parentWindow = views.first()->window();
            }
        }
        const QString newName = QInputDialog::getText(parentWindow, "Edit Cell Name", "Enter new name:",
                                                      QLineEdit::Normal, oldName).trimmed();

        if (!newName.isEmpty() && newName != oldName) {
            const auto *canvas = qobject_cast<QCADScene *>(scene());
            if (canvas && canvas->portNames().contains(newName)) {
                if (auto *editor = qobject_cast<MainWindow *>(canvas->parent()))
                    editor->printToStatusBar(MainWindow::tr("Port name %1 is already in use.").arg(newName));
                event->accept();
                return;
            }
            createNameLabel(newName);
            IOName = newName;
            simon::name(*this) = newName.toStdString();
            if (QCADScene *qcadScene = qobject_cast<QCADScene *>(scene())) {
                const QVariant fastLayer = data(QCADScene::FastLayerRole);
                const QVariant fastIndex = data(QCADScene::FastIndexRole);
                if (fastLayer.isValid() && fastIndex.isValid()) {
                    qcadScene->updateFastCellName(fastLayer.toInt(), fastIndex.toInt(), newName);
                }
            }

            // The view's top-level window may be the tab host.
            if (auto *editor = scene() ? qobject_cast<MainWindow *>(scene()->parent()) : nullptr) {
                if (getCellType() == CellType::InputCell) editor->refreshInputNames();
                editor->setDirty(true);
                editor->pushUndoSnapshot();
            }
        }
    }
    QGraphicsItem::mouseDoubleClickEvent(event);
}


QVariant QCADCellItem::itemChange(GraphicsItemChange change, const QVariant &value)
{
    // New items must also follow the current zoom after an import or undo.
    if (change == ItemSceneHasChanged && scene())
        setCacheMode(QCADView::useCellCache(scene()) ? DeviceCoordinateCache : NoCache);
    if (change == ItemSceneHasChanged || change == ItemZValueHasChanged)
        if (auto *canvas = qobject_cast<QCADScene *>(scene())) canvas->updateCellInteraction(this);
    return QGraphicsItem::itemChange(change, value);
}

void QCADCellItem::createNameLabel(const QString &name) {
    if (name.isEmpty()) {
        if (nameLabel != nullptr) {
            nameLabel->setVisible(false);
        }
        return;
    }
    if (nameLabel == nullptr) {
        nameLabel = new CellNameLabel(name, this);
        nameLabel->setGraphicsEffect(new CellLabelEffect(nameLabel));
        setLabelShift(manualLabelShift);
    }
    configureCellNameLabel(nameLabel, name);
    nameLabel->setVisible(true);
}
