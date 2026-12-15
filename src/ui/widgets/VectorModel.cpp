#include "VectorModel.h"

#include <QCoreApplication>
#include <QHash>
#include <algorithm>
#include <functional>
#include <limits>
#include <utility>

namespace {
class VectorEdit final : public QUndoCommand
{
public:
    VectorEdit(std::function<void()> apply, std::function<void()> revert)
        : apply_(std::move(apply)), revert_(std::move(revert)) {}

    void redo() override { apply_(); }
    void undo() override { revert_(); }

private:
    std::function<void()> apply_;
    std::function<void()> revert_;
};
}

VectorModel::VectorModel(QObject *parent) : QAbstractTableModel(parent) {}

void VectorModel::setInputs(const QVector<QString> &names)
{
    if (names == names_) return;

    // Placement changes can reorder the inputs without changing the circuit.
    // Match by signal name so that a stimulus never moves to another pin.
    QHash<QString, int> oldRows;
    for (int row = 0; row < names_.size(); ++row)
        oldRows.insert(names_.at(row), row);
    QVector<bool> locks(names.size(), false);
    QVector<QByteArray> remapped;
    if (!names.isEmpty()) {
        remapped.fill(QByteArray(names.size(), '0'), names_.isEmpty() ? 1 : vectorCount());
        for (int row = 0; row < names.size(); ++row) {
            const int old = oldRows.value(names.at(row), -1);
            if (old < 0) continue;
            locks[row] = locks_.at(old);
            for (int i = 0; i < vectorCount(); ++i)
                remapped[i][row] = vectors_.at(i).at(old);
        }
    }

    const bool edited = !names_.isEmpty() && !names.isEmpty()
                        && (!history_.isClean() || names.size() != names_.size()
                            || std::any_of(names.cbegin(), names.cend(),
                                           [&](const auto &name) { return !oldRows.contains(name); }));
    beginResetModel();
    names_ = names;
    locks_.swap(locks);
    vectors_.swap(remapped);
    endResetModel();
    history_.clear();
    if (edited) history_.resetClean();
    else history_.setClean();
}

int VectorModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : names_.size();
}

int VectorModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : FirstVector + vectorCount();
}

QVariant VectorModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role == Qt::ToolTipRole && orientation == Qt::Horizontal && section == 1)
        return QCoreApplication::translate("Typewindow", "Lock a row to prevent bit edits. Its values still drive the circuit.");
    if (role == Qt::ToolTipRole && orientation == Qt::Vertical && section >= 0 && section < rowCount())
        return names_.at(section);
    if (role != Qt::DisplayRole || section < 0) return {};
    if (orientation == Qt::Vertical)
        return section < rowCount() ? QVariant(names_.at(section)) : QVariant();
    if (section >= columnCount()) return {};
    if (section == 0) return QCoreApplication::translate("Typewindow", "Input");
    if (section == 1) return QCoreApplication::translate("Typewindow", "Lock");
    return section - FirstVector + 1;
}

QVariant VectorModel::data(const QModelIndex &index, int role) const
{
    if (index.model() != this || !index.isValid()
        || index.row() >= rowCount() || index.column() >= columnCount()) return {};
    const int row = index.row(), column = index.column();
    if (role == Qt::ToolTipRole && column == 0) return names_.at(row);
    if (role == Qt::TextAlignmentRole && column > 0) return int(Qt::AlignCenter);
    if (column == 1 && role == Qt::CheckStateRole)
        return locked(row) ? Qt::Checked : Qt::Unchecked;
    if (role != Qt::DisplayRole && role != Qt::EditRole) return {};
    if (column == 0) return names_.at(row);
    if (column == 1) return {};
    return vectors_.at(column - FirstVector).at(row) == '1'
           ? QStringLiteral("1") : QStringLiteral("0");
}

Qt::ItemFlags VectorModel::flags(const QModelIndex &index) const
{
    if (!index.isValid() || index.model() != this) return Qt::NoItemFlags;
    auto flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.column() == 1) flags |= Qt::ItemIsUserCheckable;
    return flags;
}

bool VectorModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (index.model() != this || !index.isValid()
        || index.row() >= rowCount() || index.column() >= columnCount()) return false;
    const int row = index.row(), column = index.column();
    if (column == 1 && role == Qt::CheckStateRole) {
        const bool lock = value.toBool();
        if (locked(row) == lock) return true;
        locks_[row] = lock;
        emit dataChanged(this->index(row, 0), this->index(row, columnCount() - 1));
        return true;
    }
    if (role != Qt::EditRole || column < FirstVector || locked(row)) return false;
    const auto text = value.toString();
    if (text != QStringLiteral("0") && text != QStringLiteral("1")) return false;
    const char bit = text.at(0).toLatin1();
    const char previous = vectors_.at(column - FirstVector).at(row);
    if (previous != bit) {
        history_.push(new VectorEdit(
            [this, row, column, bit] { writeBit(row, column, bit); },
            [this, row, column, previous] { writeBit(row, column, previous); }));
    }
    return true;
}

void VectorModel::writeBit(int row, int column, char bit)
{
    vectors_[column - FirstVector][row] = bit;
    const auto cell = index(row, column);
    emit dataChanged(cell, cell, {Qt::DisplayRole, Qt::EditRole});
}

bool VectorModel::validVectors(const QVector<QByteArray> &vectors) const
{
    if (names_.isEmpty() || vectors.isEmpty()
        || vectors.size() > std::numeric_limits<int>::max() - FirstVector) return false;
    for (const auto &bits : vectors) {
        if (bits.size() != rowCount()) return false;
        for (char bit : bits)
            if (bit != '0' && bit != '1') return false;
    }
    return true;
}

void VectorModel::replaceVectors(const QVector<QByteArray> &vectors)
{
    if (!validVectors(vectors)) return;
    applyVectors(vectors);
    history_.clear();
    history_.setClean();
}

void VectorModel::insertVectors(int index, const QVector<QByteArray> &vectors)
{
    if (index < 0 || index > vectorCount() || !validVectors(vectors)
        || vectors.size() > std::numeric_limits<int>::max() - columnCount()) return;
    history_.push(new VectorEdit(
        [this, index, vectors] { insertAt(index, vectors); },
        [this, index, count = vectors.size()] { removeAt(index, count); }));
}

void VectorModel::removeVector(int index)
{
    if (index < 0 || index >= vectorCount()) return;
    history_.push(new VectorEdit(
        [this, index] { removeAt(index, 1); },
        [this, index, bits = vectors_.at(index)] { insertAt(index, {bits}); }));
}

void VectorModel::insertAt(int index, const QVector<QByteArray> &vectors)
{
    const int start = index + FirstVector;
    beginInsertColumns({}, start, start + vectors.size() - 1);
    vectors_.insert(index, vectors.size(), QByteArray());
    std::copy(vectors.cbegin(), vectors.cend(), vectors_.begin() + index);
    endInsertColumns();
    if (start + vectors.size() < columnCount())
        emit headerDataChanged(Qt::Horizontal, start + vectors.size(), columnCount() - 1);
}

void VectorModel::removeAt(int index, int count)
{
    const int start = index + FirstVector;
    beginRemoveColumns({}, start, start + count - 1);
    vectors_.remove(index, count);
    endRemoveColumns();
    if (start < columnCount())
        emit headerDataChanged(Qt::Horizontal, start, columnCount() - 1);
}

void VectorModel::applyVectors(const QVector<QByteArray> &vectors)
{
    // Keep the current cell and selection whenever their columns survive.
    if (vectors == vectors_) return;
    const int shared = qMin(vectorCount(), vectors.size());
    if (vectorCount() > shared) removeAt(shared, vectorCount() - shared);
    if (vectors.size() > shared) insertAt(shared, vectors.mid(shared));
    if (shared > 0) {
        std::copy_n(vectors.cbegin(), shared, vectors_.begin());
        emit dataChanged(index(0, FirstVector), index(rowCount() - 1, FirstVector + shared - 1));
    }
}

void VectorModel::fillCombinations()
{
    QVector<int> freeRows;
    for (int row = 0; row < rowCount(); ++row)
        if (!locked(row)) freeRows.append(row);
    if (names_.isEmpty() || freeRows.size() > 10) return;

    const auto base = vectors_.isEmpty() ? QByteArray(rowCount(), '0') : vectors_.first();
    QVector<QByteArray> combinations(1 << freeRows.size(), base);
    for (int i = 0; i < combinations.size(); ++i) {
        for (int bit = 0; bit < freeRows.size(); ++bit)
            combinations[i][freeRows.at(bit)] = (i >> (freeRows.size() - 1 - bit)) & 1 ? '1' : '0';
    }
    if (vectors_ == combinations) return;
    history_.push(new VectorEdit(
        [this, combinations] { applyVectors(combinations); },
        [this, previous = vectors_] { applyVectors(previous); }));
}
