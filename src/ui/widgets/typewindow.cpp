#include "typewindow.h"
#include "simulation/IO.hpp"
#include "ui/UiScale.h"
#include <QSaveFile>
#include <QVBoxLayout>
#include <QToolBar>
#include <QHeaderView>
#include <QStandardItem>
#include <QStyledItemDelegate>
#include <QCheckBox>
#include <QSpinBox>

// 禁止编辑的委托类
class NoEditDelegate : public QStyledItemDelegate
{
public:
    NoEditDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

    QWidget *createEditor(QWidget *, const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return nullptr;  // 禁止双击编辑
    }

    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (index.sibling(index.row(), 1).data(Qt::CheckStateRole).toInt() == Qt::Unchecked)
            option->backgroundBrush = UiScale::isDark() ? QColor("#3d434b") : QColor(Qt::lightGray);
    }
};

Typewindow::Typewindow(QWidget *parent, const QVector<QString>& lablename)
    : QMainWindow(parent)
{
    setWindowTitle(tr("Input Vectors"));
    UiScale::installZoomShortcuts(this);
    resize(UiScale::windowSize(this, {560, 160}));
    // 初始化中央窗口部件
    createCentralWidget();
    this->inputname = lablename;
    // 设置表头
    model->setHorizontalHeaderLabels({tr("Input"), tr("Active")});
    model->setRowCount(lablename.size());

    for (int i = 0; i < lablename.size(); ++i) {
        model->setItem(i, 0, new QStandardItem(lablename[i]));
        auto *item = new QStandardItem();
        item->setCheckable(true);
        item->setCheckState(Qt::Checked);
        model->setItem(i, 1, item);
    }

    connect(model, &QStandardItemModel::itemChanged, this, &Typewindow::onItemChanged);

    // 设置禁止编辑的委托
    tableView->setItemDelegate(new NoEditDelegate(this));

    // 设置列宽和居中对齐
    tableView->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    UiScale::onChanged(this, [this] {
        auto *header = tableView->horizontalHeader();
        header->setDefaultSectionSize(UiScale::px(30));
        tableView->setColumnWidth(0, UiScale::px(90));
        tableView->setColumnWidth(1, qMax(UiScale::px(50), header->sectionSizeHint(1)));
        tableView->verticalHeader()->setDefaultSectionSize(UiScale::px(30));
    });

    // 初始化工具栏
    createToolBar();

    // 默认状态
    slotExhaustive();  // 默认按下exhaustive按钮
}

Typewindow::~Typewindow() {}

void Typewindow::createCentralWidget()
{
    model = new QStandardItemModel(this);
    tableView = new QTableView(this);
    tableView->setModel(model);
    tableView->setSelectionBehavior(QTableView::SelectColumns);
    tableView->horizontalHeader()->setStretchLastSection(true);

    // 设置列宽和对齐方式
    tableView->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);

    setCentralWidget(tableView);
}

void Typewindow::createToolBar()
{
    QToolBar *toolBar = addToolBar(tr("Tool Bar"));
    toolBar->setStyleSheet("QToolButton { padding-left: 0; padding-right: 0; }");
    
    openAction = new QAction(tr("Open"), this);
    saveAction = new QAction(tr("Save"), this);
    insertbeforAction = new QAction(tr("Insert Before"), this);
    insertafterAction = new QAction(tr("Insert After"), this);
    deleteAction = new QAction(tr("Delete"), this);

    connect(openAction, SIGNAL(triggered()), this, SLOT(slotOpenFile()));
    connect(saveAction, SIGNAL(triggered()), this, SLOT(slotSaveFile()));
    connect(insertbeforAction, &QAction::triggered, this, &Typewindow::slotInsertBefore);
    connect(insertafterAction, &QAction::triggered, this, &Typewindow::slotInsertAfter);
    connect(deleteAction, &QAction::triggered, this, &Typewindow::slotDeleteColumn);

    exhaustiveAction = new QAction(tr("Exhaustive"), this);
    exhaustiveAction->setCheckable(true);
    exhaustiveAction->setChecked(true);  // 默认按下

    vectortableAction = new QAction(tr("Vector Table"), this);
    vectortableAction->setCheckable(true);

    connect(exhaustiveAction, &QAction::triggered, this, &Typewindow::slotExhaustive);
    connect(vectortableAction, &QAction::triggered, this, &Typewindow::slotVectortable);

    toolBar->addAction(openAction);
    toolBar->addAction(saveAction);
    toolBar->addAction(insertbeforAction);
    toolBar->addAction(insertafterAction);
    toolBar->addAction(deleteAction);
    toolBar->addAction(exhaustiveAction);
    toolBar->addAction(vectortableAction);
}
void Typewindow::loadDataFromFile(const QString &filePath)
{
    if (filePath.isEmpty()) return;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("Input Vectors"), file.errorString());
        return;
    }
    simon::VectorTable table;
    std::istringstream source(file.readAll().toStdString());
    if (!simon::parse_vector_table(source, table)) {
        QMessageBox::warning(this, tr("Input Vectors"), tr("Invalid vector table. Check the header and binary rows."));
        return;
    }
    std::vector<std::string> inputs;
    for (const auto &label : inputname) inputs.push_back(label.toStdString());
    try {
        table.reset_names_order(inputs);
    } catch (const std::invalid_argument &error) {
        QMessageBox::warning(this, tr("Input Vectors"), QString::fromStdString(error.what()));
        return;
    }
    model->setColumnCount(2);
    for (const auto &bits : table.test_vectors) {
        const int col = model->columnCount();
        model->insertColumn(col);
        for (int row = 0; row < inputname.size(); ++row) {
            auto *item = new QStandardItem();
            item->setCheckable(true);
            item->setCheckState(bits[row] ? Qt::Checked : Qt::Unchecked);
            item->setEnabled(model->item(row, 1)->checkState() == Qt::Checked);
            model->setItem(row, col, item);
        }
    }
    updateHeaderLabels();
    slotVectortable();
    emit sendvtnames(filePath);
}

void Typewindow::slotOpenFile()
{
    QString filePath = QFileDialog::getOpenFileName(this, tr("Open File"), "", tr("Text Files (*.vt)"));
    loadDataFromFile(filePath);
}

void Typewindow::slotSaveFile()
{
    QString fileName = QFileDialog::getSaveFileName(this, tr("Save File"), "", tr("VT files (*.vt);;All files (*.*)"));

    if (!fileName.isEmpty()) {
        if (!saveFile(fileName)) {
            QMessageBox::warning(this, tr("Save Failed"), tr("Could not save the file. Please try again."));
        } else {
            QMessageBox::information(this, tr("Save Complete"), tr("The file was saved."));
        }
    }
}


void Typewindow::slotInsertBefore()
{
    int col = tableView->currentIndex().column();
    if (col > 1) {
        model->insertColumn(col);
        for (int i = 0; i < model->rowCount(); ++i) {
            auto *item = new QStandardItem();
            item->setCheckable(true);
            item->setCheckState(Qt::Unchecked);
            model->setItem(i, col, item);

            // 检查Active列的状态，并设置新列的样式
            if (model->item(i, 1)->checkState() == Qt::Unchecked) {
                item->setEnabled(false);
            }
        }
        updateHeaderLabels();
    }
}

void Typewindow::slotInsertAfter()
{
    int col = tableView->currentIndex().column();
    if (col >= 1) {
        model->insertColumn(col + 1);
        for (int i = 0; i < model->rowCount(); ++i) {
            auto *item = new QStandardItem();
            item->setCheckable(true);
            item->setCheckState(Qt::Unchecked);
            model->setItem(i, col + 1, item);

            // 检查Active列的状态，并设置新列的样式
            if (model->item(i, 1)->checkState() == Qt::Unchecked) {
                item->setEnabled(false);
            }
        }
        updateHeaderLabels();
    }
}

void Typewindow::slotDeleteColumn()
{
    int col = tableView->currentIndex().column();
    if (col > 1) {
        model->removeColumn(col);
        updateHeaderLabels();
    }
}

void Typewindow::updateHeaderLabels()
{
    for (int i = 2; i < model->columnCount(); ++i) {
        model->setHeaderData(i, Qt::Horizontal, QString::number(i - 1));
    }
}

bool Typewindow::saveFile(const QString &fileName)
{
    if (model->columnCount() <= 2 || inputname.isEmpty()) return false;
    QSaveFile file(fileName);
    if (!file.open(QFile::WriteOnly | QFile::Text)) {
        QMessageBox::warning(this, tr("Save Failed"), tr("Could not write to %1.\n%2")
                             .arg(QDir::toNativeSeparators(fileName), file.errorString()));
        return false;
    }

    QTextStream out(&file);

    // 获取总列数（包括Input、Active以及其他插入的列）
    int columnCount = model->columnCount();

    QStringList inputlable = QStringList::fromVector(this->inputname);
    out << inputlable.join(", ") << "\n";

    // 写入每行的数据
    for (int col = 2; col < columnCount; ++col)
    {
        QStringList colValues;
        for (int row = 0; row < model->rowCount(); ++row) 
        {
            QStandardItem *item = model->item(row, col);
            if (item && item->isCheckable()) {
                colValues << (item->checkState() == Qt::Checked ? "1" : "0");
            } else {
                colValues << "0"; // 如果不是Checkable的项，也可以视作未选中
            }
        }
        out << colValues.join(", ") << "\n";
    }

    out.flush();
    if (out.status() != QTextStream::Ok || !file.commit()) return false;
    emit sendvtnames(fileName);
    return true;
}

// 检查CheckBox状态并更新行的状态
void Typewindow::onItemChanged(QStandardItem *item)
{
    if (item->column() == 1) {  // 监听Active列
        int row = item->row();
        bool isActive = (item->checkState() == Qt::Checked);

        for (int col = 2; col < model->columnCount(); ++col) {
            if (!model->item(row, col)) continue;
            model->item(row, col)->setEnabled(isActive);
        }
        tableView->viewport()->update();
    }
}

// exhaustive按钮被按下时，centralWidget不可见
void Typewindow::slotExhaustive()
{
    exhaustiveAction->setChecked(true);
    vectortableAction->setChecked(false);
    centralWidget()->setVisible(false);
}

// vectortable按钮被按下时，centralWidget可见
void Typewindow::slotVectortable()
{
    vectortableAction->setChecked(true);
    exhaustiveAction->setChecked(false);
    centralWidget()->setVisible(true);
}

