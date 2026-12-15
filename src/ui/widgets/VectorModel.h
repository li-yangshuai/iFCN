#pragma once

#include <QAbstractTableModel>
#include <QByteArray>
#include <QString>
#include <QUndoStack>
#include <QVector>

class VectorModel final : public QAbstractTableModel
{
public:
    explicit VectorModel(QObject *parent = nullptr);

    void setInputs(const QVector<QString> &names);
    const QVector<QString> &inputs() const { return names_; }
    int vectorCount() const { return vectors_.size(); }
    bool locked(int row) const { return locks_.value(row); }
    const QVector<QByteArray> &vectors() const { return vectors_; }
    QUndoStack *history() { return &history_; }

    // Each byte array is one cycle, with an ASCII bit for each input row.
    // Indices here exclude the two leading signal and lock columns.
    void replaceVectors(const QVector<QByteArray> &vectors);
    void insertVectors(int index, const QVector<QByteArray> &vectors);
    void removeVector(int index);
    void fillCombinations();

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value,
                 int role = Qt::EditRole) override;

private:
    static constexpr int FirstVector = 2;
    bool validVectors(const QVector<QByteArray> &vectors) const;
    void writeBit(int row, int column, char bit);
    void insertAt(int index, const QVector<QByteArray> &vectors);
    void removeAt(int index, int count);
    void applyVectors(const QVector<QByteArray> &vectors);

    QVector<QString> names_;
    QVector<bool> locks_;
    QVector<QByteArray> vectors_;
    QUndoStack history_;
};
