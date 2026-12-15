#ifndef TYPEWINDOW_H
#define TYPEWINDOW_H
#include <QMainWindow>
#include <QVector>
#include <QTableView>
#include <QStandardItemModel>
#include <QAction>
#include <QFileDialog>
#include <QMessageBox>
#include <QTextStream>
#include <QFile>
#include <QDebug>
#include <QStringList>

class Typewindow : public QMainWindow
{
     Q_OBJECT
public:
    Typewindow(QWidget *parent, const QVector<QString>& lablename);
    ~Typewindow();

private:
    void createToolBar();
    void createCentralWidget();

    int selectedVectorColumn() const;
    void insertVector(int column);
    void updateHeaderLabels();
    void updateActions();

    bool saveFile(const QString &fileName);    //保存.vt文件

    QTableView *tableView;
    QStandardItemModel *model;

    QAction *openAction;
    QAction *saveAction;
    QAction *insertBeforeAction;
    QAction *insertAfterAction;
    QAction *deleteAction;

signals:
    void sendvtnames(const QString &fileName);


private slots:
    void loadDataFromFile(const QString &filePath);
    void slotOpenFile();
    void slotSaveFile();        
    void slotInsertBefore();
    void slotInsertAfter();
    void slotDeleteColumn();
    void onItemChanged(QStandardItem *item);

private:
    QVector<QString> inputname;

};

#endif // TYPEWINDOW_H
