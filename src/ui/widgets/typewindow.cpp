#include "typewindow.h"
#include "simulation/IO.hpp"
#include "ui/UiScale.h"
#include <QSaveFile>
#include <QLabel>
#include <QStatusBar>
#include <QToolBar>
#include <QHeaderView>
#include <QStandardItem>
#include <QStyledItemDelegate>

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
    resize(UiScale::windowSize(this, {620, 240}));
    // 初始化中央窗口部件
    createCentralWidget();
    this->inputname = lablename;
    // 设置表头
    model->setHorizontalHeaderLabels({tr("Input"), tr("Active")});
    model->setRowCount(lablename.size());
    const auto lockHint = tr("Uncheck Active to lock a row. Locked values are still saved.");
    model->horizontalHeaderItem(1)->setToolTip(lockHint);

    for (int i = 0; i < lablename.size(); ++i) {
        model->setItem(i, 0, new QStandardItem(lablename[i]));
        auto *item = new QStandardItem();
        item->setCheckable(true);
        item->setCheckState(Qt::Checked);
        item->setToolTip(lockHint);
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

    auto *hint = new QLabel(inputname.isEmpty() ? tr("Add inputs to the layout before editing vectors.") : lockHint);
    hint->setWordWrap(true);
    statusBar()->setStyleSheet("QStatusBar { background: transparent; }");
    statusBar()->addWidget(hint, 1);
    connect(tableView->selectionModel(), &QItemSelectionModel::selectionChanged, this, &Typewindow::updateActions);
    updateActions();
}

Typewindow::~Typewindow() {}

void Typewindow::createCentralWidget()
{
    model = new QStandardItemModel(this);
    tableView = new QTableView(this);
    tableView->setModel(model);
    tableView->setSelectionBehavior(QTableView::SelectColumns);
    tableView->setSelectionMode(QTableView::SingleSelection);
    tableView->horizontalHeader()->setStretchLastSection(true);

    // 设置列宽和对齐方式
    tableView->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);

    setCentralWidget(tableView);
}

void Typewindow::createToolBar()
{
    QToolBar *toolBar = addToolBar(tr("Input Vectors"));
    openAction = toolBar->addAction(tr("Open…"), this, &Typewindow::slotOpenFile);
    openAction->setObjectName("vectorOpen");
    openAction->setToolTip(tr("Load input vectors from a .vt file for simulation."));
    saveAction = toolBar->addAction(tr("Save As…"), this, &Typewindow::slotSaveFile);
    saveAction->setObjectName("vectorSave");
    saveAction->setToolTip(tr("Save the current vectors to a .vt file for simulation."));
    toolBar->addSeparator();
    insertAfterAction = toolBar->addAction(tr("Add Vector"), this, &Typewindow::slotInsertAfter);
    insertAfterAction->setObjectName("vectorInsertAfter");
    insertBeforeAction = toolBar->addAction(tr("Insert Before"), this, &Typewindow::slotInsertBefore);
    insertBeforeAction->setObjectName("vectorInsertBefore");
    insertBeforeAction->setToolTip(tr("Insert a zero vector before the selected vector column."));
    deleteAction = toolBar->addAction(tr("Delete Vector"), this, &Typewindow::slotDeleteColumn);
    deleteAction->setObjectName("vectorDelete");
    deleteAction->setToolTip(tr("Remove the selected vector column from the table."));
}

int Typewindow::selectedVectorColumn() const
{
    // The current index can outlive its selection after clearing or removing a column.
    const auto selection = tableView->selectionModel()->selection();
    if (selection.isEmpty() || selection.first().left() < 2) return -1;
    return selection.first().left();
}

void Typewindow::updateActions()
{
    const bool selected = selectedVectorColumn() >= 2;
    openAction->setEnabled(!inputname.isEmpty());
    saveAction->setEnabled(!inputname.isEmpty() && model->columnCount() > 2);
    insertAfterAction->setEnabled(!inputname.isEmpty());
    insertAfterAction->setText(selected ? tr("Insert After") : tr("Add Vector"));
    insertAfterAction->setToolTip(selected ? tr("Insert a zero vector after the selected vector column.")
                                          : tr("Add a column of zeros at the end of the table."));
    insertBeforeAction->setEnabled(selected);
    deleteAction->setEnabled(selected);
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
    tableView->clearSelection();
    updateActions();
    emit sendvtnames(filePath);
}

void Typewindow::slotOpenFile()
{
    QString filePath = QFileDialog::getOpenFileName(this, tr("Open Input Vectors"), "", tr("Input vectors (*.vt)"));
    loadDataFromFile(filePath);
}

void Typewindow::slotSaveFile()
{
    QString fileName = QFileDialog::getSaveFileName(this, tr("Save Input Vectors"), "", tr("Input vectors (*.vt);;All files (*.*)"));

    if (!fileName.isEmpty()) {
        if (!saveFile(fileName)) {
            QMessageBox::warning(this, tr("Save Failed"), tr("Could not save the file. Please try again."));
        } else {
            QMessageBox::information(this, tr("Save Complete"), tr("The file was saved."));
        }
    }
}

void Typewindow::insertVector(int column)
{
    if (inputname.isEmpty() || !model->insertColumn(column)) return;
    for (int row = 0; row < model->rowCount(); ++row) {
        auto *item = new QStandardItem();
        item->setCheckable(true);
        item->setCheckState(Qt::Unchecked);
        item->setEnabled(model->item(row, 1)->checkState() == Qt::Checked);
        model->setItem(row, column, item);
    }
    updateHeaderLabels();
    tableView->selectColumn(column);
    tableView->scrollTo(model->index(0, column));
    updateActions();
}

void Typewindow::slotInsertBefore()
{
    const int column = selectedVectorColumn();
    if (column >= 2) insertVector(column);
}

void Typewindow::slotInsertAfter()
{
    const int column = selectedVectorColumn();
    insertVector(column >= 2 ? column + 1 : model->columnCount());
}

void Typewindow::slotDeleteColumn()
{
    const int column = selectedVectorColumn();
    if (column < 2) return;
    model->removeColumn(column);
    tableView->clearSelection();
    updateHeaderLabels();
    updateActions();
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
