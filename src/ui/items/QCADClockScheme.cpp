#include"QCADClockScheme.h"
#include "ui/items/QCAPalette.h"

QCADClockScheme::QCADClockScheme(ClockPhaseType _clockPhaseType){
    setFlags(ItemIsFocusable);
    setCacheMode(DeviceCoordinateCache);
    myClockPhaseType = _clockPhaseType;
}

QCADClockScheme::QCADClockScheme(int _phase)
{
    setFlags(ItemIsFocusable);
    setCacheMode(DeviceCoordinateCache);
    myClockPhaseType = phaseTypeFromInt(_phase);
}

QCADClockScheme::ClockPhaseType QCADClockScheme::phaseTypeFromInt(int _phase)
{
    switch (_phase) {
        case -1: return Phase_None;
        case 0: return Phase_0;
        case 1: return Phase_1;
        case 2: return Phase_2;
        case 3: return Phase_3;
        default: return Phase_0;
    }
}

int QCADClockScheme::phase() const
{
    return static_cast<int>(myClockPhaseType);
}

void QCADClockScheme::setClockPhaseType(ClockPhaseType _clockPhaseType)
{
    if (myClockPhaseType == _clockPhaseType) {
        return;
    }
    myClockPhaseType = _clockPhaseType;
    update();
}

void QCADClockScheme::setPhase(int _phase)
{
    setClockPhaseType(phaseTypeFromInt(_phase));
}

void QCADClockScheme::paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *)
{
    constexpr int size = CLOCK_SCHEME_SIZE_5;
    const QRectF zone(-size / 2, -size / 2, size, size);
    if (myClockPhaseType != Phase_None) {
        painter->fillRect(zone, qca_palette::zone(phase()));
        return;
    }
    painter->save();
    painter->setPen(QPen(QColor(80, 80, 80, 150), 1, Qt::DashLine));
    painter->setBrush(Qt::NoBrush);
    painter->drawRect(zone);
    painter->drawLine(zone.topLeft(), zone.bottomRight());
    painter->restore();
}

QRectF QCADClockScheme ::boundingRect() const{
    qreal penwidth = 0.5;
    return QRectF(-CLOCK_SCHEME_SIZE_5/2-penwidth/2, -CLOCK_SCHEME_SIZE_5/2-penwidth/2, 
                 CLOCK_SCHEME_SIZE_5+penwidth, CLOCK_SCHEME_SIZE_5+penwidth);
}
