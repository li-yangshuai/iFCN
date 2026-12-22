#include <QLineEdit>
#include <QMouseEvent>
#include <QScreen>
#include <QSignalBlocker>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QApplication>

#include "LayerComboBox.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"

namespace {
// Keep original names in the model for QCA export and user-defined layers.
QString displayName(const QString &name)
{
    if (name == "Main Cell Layer") return LayerComboBox::tr("Main Cell Layer");
    if (name == "second layer") return LayerComboBox::tr("second layer");
    if (name == "third layer") return LayerComboBox::tr("third layer");
    return name;
}

QString layerTip(const QString &name)
{
    return LayerComboBox::tr("%1 — Toggle visibility or activate this layer for editing").arg(displayName(name));
}

// The same geometry is used for painting, sizing the popup and hit testing.
struct LayerRow
{
    static QString visibilityText(bool visible)
    {
        return visible ? LayerComboBox::tr("Visible") : LayerComboBox::tr("Hidden");
    }

    static QString activeText(bool active)
    {
        return active ? LayerComboBox::tr("Active") : LayerComboBox::tr("Activate");
    }

    LayerRow(QRect rect, QFont font)
    {
        using UiScale::px;
        font.setBold(true);
        const QFontMetrics metrics(font);
        const auto controlWidth = [&metrics](const QString &on, const QString &off) {
            return qMax(metrics.horizontalAdvance(on), metrics.horizontalAdvance(off)) + UiScale::px(14);
        };
        const int gap = px(6);
        const int activeWidth = controlWidth(activeText(true), activeText(false));
        const int visibleWidth = controlWidth(visibilityText(true), visibilityText(false));
        active = rect.adjusted(0, px(4), -gap, -px(4));
        active.setLeft(active.right() - activeWidth + 1);
        visible = active.translated(-activeWidth - gap, 0);
        visible.setLeft(visible.right() - visibleWidth + 1);
        const int leftMargin = px(8);
        controlsWidth = leftMargin + activeWidth + visibleWidth + 3 * gap;
        label = rect.adjusted(leftMargin, 0, leftMargin - controlsWidth, 0);
    }

    QRect label, visible, active;
    int controlsWidth;
};

class LayerItemDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        painter->save();
        const LayerRow row(option.rect, option.font);
        const bool selected = option.state & QStyle::State_Selected;
        const bool visible = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
        const bool active = index.data(LayerComboBox::ActiveLayerRole).toBool();
        const bool dark = UiScale::isDark();
        const QColor base(dark ? "#21252b" : "#ffffff");
        const QColor highlight(dark ? "#3e4451" : "#dbeafe");
        const QColor text(dark ? "#d7dae0" : "#273342");
        painter->fillRect(option.rect, selected ? highlight : base);
        painter->setPen(text);
        QFont font = option.font;
        font.setBold(active);
        painter->setFont(font);
        painter->drawText(row.label, Qt::AlignVCenter | Qt::AlignLeft,
                          QFontMetrics(font).elidedText(displayName(index.data().toString()), Qt::ElideRight, row.label.width()));

        font.setBold(true);
        painter->setFont(font);
        painter->setRenderHint(QPainter::Antialiasing);
        const auto drawBadge = [&](QRect rect, const QString &label, bool enabled, QColor accent) {
            painter->setPen(enabled ? accent : UiScale::color(QColor("#aeb7c2")));
            painter->setBrush(enabled ? accent : base);
            painter->drawRoundedRect(rect, UiScale::px(3), UiScale::px(3));
            painter->setPen(enabled ? base : text);
            painter->drawText(rect, Qt::AlignCenter, label);
        };
        drawBadge(row.visible, LayerRow::visibilityText(visible), visible, dark ? "#98c379" : "#166534");
        drawBadge(row.active, LayerRow::activeText(active), active, dark ? "#61afef" : "#1d4ed8");
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QFont font = option.font;
        font.setBold(true);
        const QFontMetrics metrics(font);
        const LayerRow row(QRect(), font);
        return QSize(metrics.horizontalAdvance(displayName(index.data().toString())) + row.controlsWidth,
                     metrics.height() + UiScale::px(16));
    }
};
}

LayerComboBox::LayerComboBox(QWidget *parent) : QComboBox(parent)
{
    pLineEdit = new QLineEdit(this); 
    pLineEdit->setReadOnly(true);  
    pLineEdit->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    this->setLineEdit(pLineEdit);
    this->lineEdit()->disconnect();
    // Qt may refresh the line edit from the raw model on a reset or a
    // selection change even while the combo box signals are blocked.
    const auto displayLayer = [this](const QString &name) {
        const auto shown = name == "Main Cell Layer" && property("shortLayer").toBool()
            ? tr("Main") : displayName(name);
        if (pLineEdit->text() != shown) pLineEdit->setText(shown);
    };
    connect(pLineEdit, &QLineEdit::textChanged, this, displayLayer);

    m_model = new QStandardItemModel(this);
    this->setModel(m_model); 

    pListView = new QListView(this);
    pListView->setItemDelegate(new LayerItemDelegate(pListView));
    pListView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setView(pListView);
    pListView->viewport()->installEventFilter(this);
    pListView->installEventFilter(this);
    setMinimumContentsLength(12);
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);

    parentWindow = parent;

    connect(this, SIGNAL(currentIndexChanged(int)), this, SLOT(slotLayerIndexChanged(int))); 
    UiScale::onLanguageChanged(this, [this, displayLayer] {
        // The model stores the names written to QCA files. Only localize their presentation.
        const QSignalBlocker block(m_model);
        for (int i = 0; i < m_model->rowCount(); ++i) {
            auto *item = m_model->item(i);
            item->setToolTip(layerTip(item->text()));
        }
        displayLayer(GetSelItemText());
    });
}

LayerComboBox::~LayerComboBox()
{

} 

void LayerComboBox::AddItem(const QString &layerName /*= QString("New Layer")*/, bool visibleChecked /*= true*/, const QVariant &userData /*= QVariant()*/)
{
    QStandardItem* layerItem = new QStandardItem(layerName);
    layerItem->setToolTip(layerTip(layerName));
    layerItem->setCheckState(visibleChecked ? Qt::Checked : Qt::Unchecked);
    layerItem->setData(userData, Qt::UserRole + 1); 
    layerItem->setData(false, ActiveLayerRole);
 
    //qDebug() << tr("m_model") << m_model->rowCount();
    m_model->appendRow(layerItem); 
    //qDebug() << tr("m_model") << m_model->rowCount();

    if (m_model->rowCount() == 1) {
        setCurrentIndex(0);
        setActiveLayer(0);
    }

    UpdateText(); 
}

void LayerComboBox::AddItems(const QList<ItemInfo> &lstItemInfo)
{
    for (auto a : lstItemInfo)
    {
        AddItem(a.layerName, a.visibleChecked, a.userData);  
    }
}

/*
void LayerComboBox::AddItems(const QMap<QString, bool> &mapStrChk)
{
    for (auto it = mapStrChk.begin(); it != mapStrChk.end(); ++it) 
    {
        AddItem(it.key(), it.value());
    }
}
*/

void LayerComboBox::AddItems(const QList<QString> &lstStr)
{
    for (auto a : lstStr)   
    {
        AddItem(a, true); 
    }
}

void LayerComboBox::RemoveItem(int idx)
{
    m_model->removeRow(idx);    
    if (m_model->rowCount() > 0) {
        const int nextIndex = qBound(0, currentIndex(), m_model->rowCount() - 1);
        setCurrentIndex(nextIndex);
        setActiveLayer(nextIndex);
    }
    UpdateText();
} 

/*
void LayerComboBox::Clear()
{
    m_model->clear();  
    UpdateText(); 
}
*/

/*
QStringList LayerComboBox::GetSelItemsText()
{
    QStringList lst;  
    QString layerName = pLineEdit->text();  
    if (layerName.isEmpty())  
    {
        return lst; 
    }
    else   
    {
        return pLineEdit->text().split(",");  
    }
}
*/

QString LayerComboBox::GetSelItemText()
{
    return GetItemText(currentIndex());
}

/*
QList<ItemInfo> LayerComboBox::GetSelItemsInfo()
{
    QList<ItemInfo> lstInfo;   
    for (int i = 0; i < m_model->rowCount(); i++)  
    {
        QStandardItem* item = m_model->item(i);   
        if (item->checkState() == Qt::Unchecked) continue;    

        ItemInfo info;   
        info.idx = i;  
        info.layerName = item->text();  
        info.visibleChecked = true; 
        info.userData = item->data(Qt::UserRole + 1);   

        lstInfo << info;  
    } 
    return lstInfo;
}
*/

ItemInfo LayerComboBox::GetSelItemInfo()
{
    ItemInfo info;   
    int idx = currentIndex();
    if(idx == -1) return info;

    QStandardItem* item = m_model->item(idx);  
    if (nullptr == item) return info; 

    info.idx = idx;
    info.layerName = item->text(); 
    info.visibleChecked = (item->checkState() == Qt::Checked);   
    info.userData = item->data(Qt::UserRole + 1); 

    return info; 
}

QStandardItem* LayerComboBox::GetSelItem()
{
    int idx = currentIndex();
    if(idx == -1) return nullptr;

    //QStandardItem* item = m_model->item(idx);  
    //return item;
    return m_model->item(idx);  
}
    
QString LayerComboBox::GetItemText(int idx)
{
    if (idx < 0 || idx >= m_model->rowCount()) 
    {
        return QString("");    
    }
    return m_model->item(idx)->text();
}

ItemInfo LayerComboBox::GetItemInfo(int idx)
{
    ItemInfo info;   
    if (idx < 0 || idx >= m_model->rowCount())  
    {
        return info;   
    } 

    QStandardItem* item = m_model->item(idx);

    info.idx = idx;
    info.layerName = item->text(); 
    info.visibleChecked = (item->checkState() == Qt::Checked);   
    info.userData = item->data(Qt::UserRole + 1); 

    return info; 
}

QStandardItem* LayerComboBox::GetItem(int idx)
{
    if (idx < 0 || idx >= m_model->rowCount()) 
    {
        return nullptr;
    }
    return m_model->item(idx);  
}

int LayerComboBox::GetNumRows()
{
    return m_model->rowCount();
}

void LayerComboBox::showPopup()
{
    emit showingPopup();
    // Size the popup independently of the compact toolbar field.
    const QScreen *screen = QGuiApplication::screenAt(mapToGlobal(rect().center()));
    if (!screen) screen = QGuiApplication::primaryScreen();
    const int width = pListView->sizeHintForColumn(0) + pListView->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    pListView->setMinimumWidth(qMin(width, screen->availableGeometry().width() - UiScale::px(24)));
    QComboBox::showPopup();
}

void LayerComboBox::hidePopup()
{
    controlPressed = false;
    emit hidingPopup();
    QComboBox::hidePopup();
}

bool LayerComboBox::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == pListView && event->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Space) {
        slotActivated(pListView->currentIndex().row());
        return true;
    }
    if (obj == pListView->viewport() && event->type() == QEvent::MouseButtonRelease && controlPressed) {
        controlPressed = false;
        return true; // A visibility click must not also activate that layer.
    }
    if (obj == pListView->viewport() && event->type() == QEvent::MouseButtonPress) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const QModelIndex index = pListView->indexAt(mouse->pos());
        if (mouse->button() != Qt::LeftButton || !index.isValid())
            return QComboBox::eventFilter(obj, event);

        const LayerRow row(pListView->visualRect(index), pListView->font());
        if (row.visible.contains(mouse->pos())) {
            controlPressed = true;
            auto *item = m_model->item(index.row());
            item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
            slotVisible(index.row());
            return true;
        }
        if (row.active.contains(mouse->pos())) {
            controlPressed = true;
            slotActivated(index.row());
            return true;
        }
    }
    return QComboBox::eventFilter(obj, event);
}

void LayerComboBox::mousePressEvent(QMouseEvent * event)
{
    QComboBox::mousePressEvent(event);
    event->accept();
}

void LayerComboBox::mouseReleaseEvent(QMouseEvent * event)
{
    QComboBox::mouseReleaseEvent(event);
    event->accept(); 
}

void LayerComboBox::mouseMoveEvent(QMouseEvent * event)
{
    QComboBox::mouseMoveEvent(event);
    event->accept();
}

/*
void LayerComboBox::UpdateText()
{
    QStringList lstTxt;  
    for (int i = 0; i < m_model->rowCount(); ++i) 
    {      
        QStandardItem* item = m_model->item(i); 
        if (item->checkState() == Qt::Unchecked) continue; 

        lstTxt << item->text(); 
    }
    pLineEdit->setText(lstTxt.join(",")); 
    pLineEdit->setToolTip(lstTxt.join("\n"));
}
*/

void LayerComboBox::UpdateText()
{
    int idx = currentIndex();

    if(idx == -1 || idx >= m_model->rowCount())
    {
        pLineEdit->clear();
        return;
    }

    QStandardItem* item = m_model->item(idx);  
    //qDebug() << tr("d") << item << item->child(0,0) << item->child(0,1);
    //qDebug() << tr("dd") << item->child(0,0) << item->child(0,0)->row() << item->child(0,0)->column();
    //qDebug() << tr("ddd") << item->child(0,1) << item->child(0,1)->row() << item->child(0,1)->column();

    pLineEdit->setText(item->text());
}

void LayerComboBox::setActiveLayer(int idx)
{
    for (int row = 0; row < m_model->rowCount(); ++row) {
        if (QStandardItem *item = m_model->item(row)) {
            item->setData(row == idx, ActiveLayerRole);
        }
    }
    pListView->viewport()->update();
}

/*
void LayerComboBox::slotActivated(int idx)
{
    QStandardItem* item = m_model->item(idx);
    if (nullptr == item) return; 

    Qt::CheckState state = (item->checkState() == Qt::Checked) ? Qt::Unchecked : Qt::Checked; 
    item->setCheckState(state);  
    UpdateText();
}
*/

void LayerComboBox::slotLayerIndexChanged(int idx)
{
    QStandardItem* item = m_model->item(idx);  
    if (nullptr == item) return; 

    setActiveLayer(idx);
    pLineEdit->setText(item->text());
}

void LayerComboBox::slotActivated(int idx)
{
    QStandardItem* item = m_model->item(idx);  
    if (nullptr == item) return; 

    setCurrentIndex(idx);
    setActiveLayer(idx);
    pLineEdit->setText(item->text());
    emit currentActiveIndex(idx);
}

void LayerComboBox::slotVisible(int idx)
{
    QStandardItem* item = m_model->item(idx);  
    if (nullptr == item) return; 

    bool state = item->checkState() == Qt::Checked;
    auto *mainWindow = qobject_cast<MainWindow *>(parentWindow);
    if (!mainWindow || !mainWindow->scene) return;
    if (idx >= 0 && idx < mainWindow->layers.size()) {
        for (auto layerItem : mainWindow->layers[idx]) {
            layerItem->setVisible(state);
        }
    }
    mainWindow->scene->setFastLayerVisible(idx, state);

    // static_cast<MainWindow *>(parentWindow)->layers[idx]->setVisible(state);
    // static_cast<MainWindow *>(parentWindow)->layers[idx]->setActive(state);
}
