#include "typewindow.h"
#include "VectorModel.h"
#include "simulation/IO.hpp"
#include "ui/UiScale.h"
#include <QApplication>
#include <QAction>
#include <QTextStream>
#include <sstream>
#include <QClipboard>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// QCADesigner lists input names in comments before its active-input mask.
// Treat neither that mask nor inactive pins as ordinary stimulus bits.
bool readQcaVectors(const QByteArray &bytes, simon::VectorTable &data, bool &inactive)
{
    bool names = false;
    bool mask = false;
    for (auto line : bytes.split('\n')) {
        line = line.trimmed();
        if (line.isEmpty() || line == "%%VECTOR TABLE%%") continue;
        if (line.startsWith('#')) {
            const auto comment = line.mid(1).trimmed();
            if (comment.contains("Most Significant Bit")) names = true;
            else if (comment.contains("active input mask")) names = false;
            else if (names) data.names.push_back(comment.toStdString());
            continue;
        }
        line = line.split('#').first().simplified().replace(" ", "");
        if (line.isEmpty() || size_t(line.size()) != data.names.size()) return false;
        for (const char bit : line)
            if (bit != '0' && bit != '1') return false;
        if (!mask) {
            mask = true;
            names = false;
            inactive = line.contains('0');
            if (inactive) return false;
            continue;
        }
        auto &bits = data.test_vectors.emplace_back();
        bits.reserve(data.names.size());
        for (const char bit : line) bits.push_back(bit - '0');
    }
    return !data.test_vectors.empty();
}

class BitDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (index.column() == 0) {
            QStyledItemDelegate::paint(p, option, index);
            return;
        }
        const auto *model = static_cast<const VectorModel *>(index.model());
        const bool locked = model->locked(index.row());
        const bool dark = UiScale::isDark();
        const auto rect = option.rect;
        const auto accent = QColor(dark ? "#79b8ff" : "#0668b4");
        p->save();
        if (index.column() == 1) {
            QStyleOptionButton check;
            check.rect = QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter,
                                             QSize(15, 15), rect);
            check.state = QStyle::State_Enabled | (locked ? QStyle::State_On : QStyle::State_Off);
            QApplication::style()->drawPrimitive(QStyle::PE_IndicatorCheckBox, &check, p);
        } else {
            const bool high = index.data().toString() == "1";
            const bool selected = option.state & QStyle::State_Selected;
            if (high || selected || (option.state & QStyle::State_MouseOver)) {
                QColor tint = accent;
                tint.setAlpha((high ? 38 : 0) + (selected ? 32 : 10));
                p->fillRect(rect, tint);
            }
            if (option.state & QStyle::State_HasFocus) {
                p->setPen(accent);
                p->drawRect(rect.adjusted(0, 0, -1, -1));
            }
            auto font = option.font;
            font.setBold(high);
            p->setFont(font);
            p->setPen(locked ? QColor(dark ? "#939bab" : "#788491") :
                      high ? accent : option.palette.color(QPalette::Text));
            p->drawText(rect, Qt::AlignCenter, index.data().toString());
        }
        p->restore();
    }

    // The view handles whole-cell clicks and keyboard toggles, including
    // the lock column. Do not toggle twice on the check indicator.
    bool editorEvent(QEvent *, QAbstractItemModel *, const QStyleOptionViewItem &, const QModelIndex &) override
    {
        return false;
    }
};
}

Typewindow::~Typewindow()
{
    // The child model's undo stack emits cleanChanged on destruction, after
    // the strings used by updateTitle() would already have been released.
    model->history()->disconnect(this);
}

Typewindow::Typewindow(QWidget *parent, const QVector<QString> &names)
    : QMainWindow(parent, Qt::Window), model(new VectorModel(this)), table(new QTableView),
      engine(new QComboBox), run(new QPushButton(tr("Run Simulation"))),
      summary(new QLabel), hint(new QLabel), fileLabel(new QLabel)
{
    setObjectName("inputVectors");
    UiScale::installZoomShortcuts(this);
    auto *surface = new QWidget;
    setCentralWidget(surface);
    auto *layout = new QVBoxLayout(surface);
    // Allow the resize event to select compact labels before Qt enforces
    // the previous (wide) toolbar's minimum size.
    this->layout()->setSizeConstraint(QLayout::SetNoConstraint);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    setMinimumSize(440, 224);
    layout->setContentsMargins(10, 8, 10, 9);
    layout->setSpacing(7);
    auto *files = new QHBoxLayout;
    auto *tools = new QHBoxLayout;
    auto *bottom = new QHBoxLayout;
    files->setSpacing(4);
    tools->setSpacing(4);
    layout->addLayout(files);
    layout->addLayout(tools);
    layout->addWidget(table, 1);
    layout->addLayout(bottom);

    const auto command = [this](QHBoxLayout *row, const char *name, const QString &text,
                                const QString &tip, QKeySequence key, auto slot) {
        auto *action = new QAction(text, this);
        action->setObjectName(name);
        action->setShortcut(key);
        action->setToolTip(key.isEmpty() ? tip : tip + "  (" + key.toString(QKeySequence::NativeText) + ")");
        connect(action, &QAction::triggered, this, slot);
        auto *button = new QToolButton;
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setAccessibleName(text);
        row->addWidget(button);
        return action;
    };
    fileLabel->setObjectName("vectorFile");
    fileLabel->setTextFormat(Qt::PlainText);
    fileLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    files->addWidget(fileLabel, 1);
    openAction = command(files, "vectorOpen", tr("Open…"), tr("Load a .vt file and match inputs by name."),
                         QKeySequence::Open, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Open Input Vectors"), filePath, tr("Input vectors (*.vt)"));
        if (!path.isEmpty() && maybeSave()) loadDataFromFile(path);
    });
    saveAction = command(files, "vectorSave", tr("Save As…"), tr("Save a copy of the current vectors as a .vt file."),
                         QKeySequence::Save, [this] { saveAs(); });
    auto *undo = command(files, "vectorUndo", tr("Undo"), tr("Undo the last vector edit."),
                         QKeySequence::Undo, [this] { model->history()->undo(); });
    auto *redo = command(files, "vectorRedo", tr("Redo"), tr("Redo the last vector edit."),
                         QKeySequence::Redo, [this] { model->history()->redo(); });
    undo->setEnabled(false);
    redo->setEnabled(false);
    connect(model->history(), &QUndoStack::canUndoChanged, undo, &QAction::setEnabled);
    connect(model->history(), &QUndoStack::canRedoChanged, redo, &QAction::setEnabled);
    connect(model->history(), &QUndoStack::cleanChanged, this, [this](bool clean) {
        setWindowModified(!clean);
        updateTitle();
    });

    insertAction = command(tools, "vectorInsertAfter", tr("+ Add"), tr("Add a vector after the current column."),
                           Qt::Key_Insert, [this] {
        const int selected = selectedVector();
        insertVector(selected < 0 ? model->vectorCount() : selected + 1);
    });
    beforeAction = command(tools, "vectorInsertBefore", tr("Insert Before"), tr("Insert a vector before the selected column."),
                           Qt::SHIFT | Qt::Key_Insert, [this] { insertVector(selectedVector()); });
    duplicateAction = command(tools, "vectorDuplicate", tr("Duplicate"), tr("Copy this vector into the next cycle."),
                              Qt::CTRL | Qt::Key_D, [this] { insertVector(selectedVector() + 1, true); });
    deleteAction = command(tools, "vectorDelete", tr("Delete"), tr("Remove the selected vector column from the table."),
                           QKeySequence::Delete, [this] {
        const int selected = selectedVector();
        model->removeVector(selected);
        selectVector(qMin(selected, model->vectorCount() - 1));
    });
    pasteAction = command(tools, "vectorPaste", tr("Paste"), tr("Paste one binary vector per line, in input order."),
                          QKeySequence::Paste, [this] { pasteVectors(); });
    generateAction = command(tools, "vectorCombinations", tr("All Combinations"),
                             tr("Replace the table with all combinations of up to 10 unlocked inputs. Locked inputs use their first value."),
                             {}, [this] {
        model->fillCombinations();
        selectVector(0);
    });
    tools->addStretch();
    summary->setObjectName("vectorCount");
    tools->addWidget(summary);

    table->setObjectName("vectorTable");
    table->setModel(model);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectColumns);
    table->setItemDelegate(new BitDelegate(table));
    table->setMouseTracking(true);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setMinimumSectionSize(24);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->verticalHeader()->setMaximumWidth(160);
    connect(table->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int offset) {
        // Keep the signal names visible when the first column scrolls out.
        table->verticalHeader()->setVisible(offset > 0);
    });
    table->installEventFilter(this);
    connect(table, &QTableView::clicked, this, [this](const QModelIndex &index) {
        if (index.column() == 1)
            model->setData(index, !model->locked(index.row()), Qt::CheckStateRole);
        else if (index.column() >= 2)
            model->setData(index, index.data().toString() == "1" ? "0" : "1");
    });
    connect(table->selectionModel(), &QItemSelectionModel::selectionChanged, this, &Typewindow::updateActions);
    connect(model, &QAbstractItemModel::dataChanged, this, &Typewindow::updateActions);
    connect(model, &QAbstractItemModel::columnsInserted, this, &Typewindow::updateActions);
    connect(model, &QAbstractItemModel::columnsRemoved, this, &Typewindow::updateActions);

    hint->setObjectName("vectorHint");
    hint->setTextFormat(Qt::PlainText);
    hint->setWordWrap(true);
    hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bottom->addWidget(hint, 1);
    engine->setObjectName("vectorEngine");
    engine->setAccessibleName(tr("Simulation engine"));
    engine->addItems({tr("Bistable"), tr("Coherence")});
    engine->setToolTip(tr("Choose a solver for this vector sequence."));
    bottom->addWidget(engine);
    settings = new QPushButton(tr("Settings…"));
    settings->setObjectName("vectorSettings");
    settings->setToolTip(tr("Simulation Settings"));
    connect(settings, &QPushButton::clicked, this, &Typewindow::settingsRequested);
    bottom->addWidget(settings);
    run->setObjectName("vectorRun");
    run->setDefault(true);
    for (int key : {Qt::Key_Return, Qt::Key_Enter})
        connect(new QShortcut(QKeySequence(Qt::CTRL | key), this), &QShortcut::activated, run, &QPushButton::click);
    run->setToolTip(tr("Simulate the current table directly. No .vt file is required. (Ctrl+Enter)"));
    bottom->addWidget(run);
    connect(run, &QPushButton::clicked, this, [this] {
        if (!canRun()) return;
        review = false;
        emit runRequested(engine->currentIndex() == 1);
    });

    setInputs(names);
    resize(UiScale::windowSize(this, {790, qBound(288, 184 + 34 * names.size(), 620)}));
    UiScale::onChanged(this, [this] { scale = -1; fitControls(); });
}

void Typewindow::fitControls()
{
    const int next = qMin(UiScale::percent(), qBound(80, width() * 100 / 735, 150));
    const bool compact = width() < 640;
    if (scale == next && property("compact").toBool() == compact) return;
    scale = next;
    setProperty("compact", compact);
    beforeAction->setText(compact ? tr("Before") : tr("Insert Before"));
    generateAction->setText(compact ? tr("All") : tr("All Combinations"));
    summary->setVisible(width() >= UiScale::px(730, scale));
    run->setText(running ? tr("Running…") : compact ? tr("Run") : tr("Run Simulation"));
    setStyleSheet(UiScale::style(
        "QWidget { font-size: @uiFont; }"
        "QLabel#vectorFile { font-weight: 600; }"
        "QLabel#vectorCount, QLabel#vectorHint { color: #53667c; }"
        "QTableView { background: @input; alternate-background-color: #f6f8fa; gridline-color: #d9dfe6; }"
        "QTableView::item { padding: 3px 6px; }"
        "QHeaderView::section { padding: 5px; background: @tabInactive; border: 0; border-right: 1px solid #d9dfe6; }"
        "QToolButton { padding: 3px 5px; min-height: 20px; }"
        "QComboBox, QPushButton { min-height: 24px; }"
        "QPushButton#vectorRun { padding: 3px 12px; font-weight: 600; }", scale));
    auto *header = table->horizontalHeader();
    header->setDefaultSectionSize(UiScale::px(48, scale));
    table->verticalHeader()->setDefaultSectionSize(UiScale::px(32, scale));
    table->setColumnWidth(0, UiScale::px(126, scale));
    table->setColumnWidth(1, UiScale::px(56, scale));
    updateTitle();
}

void Typewindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    fitControls();
    updateTitle();
}

void Typewindow::updateTitle()
{
    const auto name = filePath.isEmpty() ? tr("New vectors") : QFileInfo(filePath).fileName();
    const auto title = designName.isEmpty() ? tr("Input Vectors") : tr("Input Vectors") + " — " + designName;
    setWindowTitle(title + "[*]");
    fileLabel->setText(fileLabel->fontMetrics().elidedText(name + (isWindowModified() ? " *" : ""), Qt::ElideMiddle,
                                                         qMax(0, fileLabel->width())));
    fileLabel->setToolTip(filePath.isEmpty() ? tr("Vectors stay in this tab until you close the design.") : filePath);
}

void Typewindow::setInputs(const QVector<QString> &names)
{
    if (model->inputs() == names && !names.isEmpty() && inputError.isEmpty()) return;
    const bool changed = !model->inputs().isEmpty();
    inputError.clear();
    QSet<QString> seen;
    if (names.isEmpty()) inputError = tr("Add inputs to the layout before editing vectors.");
    for (const auto &name : names) {
        if (name.trimmed().isEmpty() || seen.contains(name)) {
            inputError = tr("Give every input a unique, nonempty name.");
            break;
        }
        if (name.trimmed() != name || name.contains(',') || name.contains('\r') || name.contains('\n')) {
            inputError = tr("Remove commas, line breaks and outer spaces from input names.");
            break;
        }
        seen.insert(name);
    }
    // A remap or an undo can temporarily remove all inputs. Keep the last
    // valid draft and its undo history until the new names are available.
    table->setEnabled(inputError.isEmpty());
    if (inputError.isEmpty()) {
        if (changed && model->inputs() != names) review = true;
        model->setInputs(names);
    }
    updateTitle();
    updateActions();
}

void Typewindow::requireReview()
{
    review = true;
    updateActions();
}

void Typewindow::setDesignName(const QString &name)
{
    designName = name;
    updateTitle();
}

void Typewindow::setCoherence(bool coherence)
{
    engine->setCurrentIndex(coherence ? 1 : 0);
}

void Typewindow::setBusy(bool busy)
{
    if (running == busy) return;
    running = busy;
    run->setText(busy ? tr("Running…") : width() < 640 ? tr("Run") : tr("Run Simulation"));
    engine->setEnabled(!busy);
    settings->setEnabled(!busy);
    updateActions();
}

bool Typewindow::canRun() const
{
    return !running && inputError.isEmpty() && model->vectorCount() > 0;
}

void Typewindow::updateActions()
{
    const bool valid = inputError.isEmpty() && model->rowCount() > 0;
    const bool selected = selectedVector() >= 0;
    openAction->setEnabled(valid);
    saveAction->setEnabled(valid && model->vectorCount());
    insertAction->setEnabled(valid);
    beforeAction->setEnabled(valid && selected);
    duplicateAction->setEnabled(valid && selected);
    deleteAction->setEnabled(valid && selected);
    pasteAction->setEnabled(valid);
    int unlocked = 0;
    for (int i = 0; i < model->rowCount(); ++i)
        if (!model->locked(i)) ++unlocked;
    generateAction->setEnabled(valid && unlocked <= 10);
    run->setEnabled(canRun());
    summary->setText(tr("Inputs %1 · Vectors %2").arg(model->rowCount()).arg(model->vectorCount()));
    if (!valid) showMessage(inputError, true);
    else if (!model->vectorCount()) showMessage(tr("Add a vector or paste a binary sequence."));
    else if (running) showMessage(tr("Simulation is using a snapshot of the inputs."));
    else if (review) showMessage(tr("Design changed. Review the vectors before running."));
    else showMessage(tr("Click a bit to toggle it. Each column is one clock cycle."));
}

void Typewindow::showMessage(const QString &message, bool error)
{
    hint->setText(message);
    hint->setToolTip(message);
    hint->setStyleSheet(error ? UiScale::style("QLabel#vectorHint { color: #b63427; }") : QString());
}

int Typewindow::selectedVector() const
{
    const auto selection = table->selectionModel()->selection();
    return selection.isEmpty() ? -1 : selection.first().left() - 2;
}

void Typewindow::selectVector(int index)
{
    if (index < 0 || index >= model->vectorCount()) return;
    const auto cell = model->index(qMax(0, table->currentIndex().row()), index + 2);
    table->setCurrentIndex(cell);
    table->scrollTo(cell);
    table->setFocus();
}

void Typewindow::insertVector(int index, bool duplicate)
{
    QByteArray bits(model->rowCount(), '0');
    const int previous = qMax(0, index - 1);
    if (previous < model->vectorCount()) {
        const auto &source = model->vectors().at(previous);
        for (int i = 0; i < bits.size(); ++i)
            if (duplicate || model->locked(i)) bits[i] = source[i];
    }
    model->insertVectors(index, {bits});
    selectVector(index);
}

bool Typewindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == table && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        const auto index = table->currentIndex();
        if (key->matches(QKeySequence::Copy) && selectedVector() >= 0) {
            QApplication::clipboard()->setText(QString::fromLatin1(model->vectors().at(selectedVector())));
            return true;
        }
        if (index.isValid() && key->modifiers() == Qt::NoModifier) {
            if (index.column() == 1 && key->key() == Qt::Key_Space) {
                model->setData(index, !model->locked(index.row()), Qt::CheckStateRole);
                return true;
            }
            if (index.column() >= 2 && (key->key() == Qt::Key_0 || key->key() == Qt::Key_1 ||
                                        key->key() == Qt::Key_Space)) {
                const bool high = key->key() == Qt::Key_Space ? index.data().toString() == "0" : key->key() == Qt::Key_1;
                model->setData(index, high ? "1" : "0");
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void Typewindow::pasteVectors()
{
    const auto lines = QApplication::clipboard()->text().split('\n');
    QVector<QByteArray> parsed;
    const QRegularExpression separator(QStringLiteral("[,\\s]+"));
    const QRegularExpression validLine(QStringLiteral("^[01]+(?:(?:\\s+|\\s*,\\s*)[01]+)*$"));
    for (int i = 0; i < lines.size(); ++i) {
        auto line = lines[i].trimmed();
        if (line.isEmpty()) continue;
        if (!validLine.match(line).hasMatch() || line.remove(separator).size() != model->rowCount()) {
            showMessage(tr("Line %1 must contain %2 bits in input order.").arg(i + 1).arg(model->rowCount()), true);
            return;
        }
        parsed.append(line.toLatin1());
    }
    if (parsed.isEmpty()) {
        showMessage(tr("Copy one binary vector per line, then paste."), true);
        return;
    }
    // Replace the initial placeholder only on an untouched new sheet.
    const bool fresh = filePath.isEmpty() && model->history()->isClean() && model->vectorCount() == 1;
    const int index = fresh ? 0 : selectedVector() < 0 ? model->vectorCount() : selectedVector() + 1;
    model->history()->beginMacro(tr("Paste"));
    if (fresh) model->removeVector(0);
    model->insertVectors(index, parsed);
    model->history()->endMacro();
    selectVector(index);
}

simon::VectorTable Typewindow::snapshot() const
{
    simon::VectorTable result;
    for (const auto &label : model->inputs()) result.names.push_back(label.toStdString());
    result.test_vectors.reserve(model->vectorCount());
    for (const auto &bits : model->vectors()) {
        auto &row = result.test_vectors.emplace_back();
        row.reserve(bits.size());
        for (char bit : bits) row.push_back(bit - '0');
    }
    return result;
}

void Typewindow::loadDataFromFile(const QString &path)
{
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        showMessage(file.errorString(), true);
        return;
    }
    auto bytes = file.readAll();
    if (bytes.startsWith("\xef\xbb\xbf")) bytes.remove(0, 3);
    simon::VectorTable data;
    const bool qca = bytes.startsWith("%%VECTOR TABLE%%");
    bool inactive = false;
    const auto read = [&] {
        if (qca) return readQcaVectors(bytes, data, inactive);
        std::istringstream source(bytes.toStdString());
        return simon::parse_vector_table(source, data);
    };
    if (!read()) {
        showMessage(inactive ? tr("Enable all inputs in QCADesigner before importing this table.")
                             : tr("Invalid vector table. Check the header and binary rows."), true);
        return;
    }
    std::vector<std::string> labels;
    for (const auto &name : model->inputs()) labels.push_back(name.toStdString());
    try {
        data.reset_names_order(labels);
    } catch (const std::invalid_argument &) {
        showMessage(tr("The .vt header must name each input in this design exactly once."), true);
        return;
    }
    QVector<QByteArray> vectors;
    vectors.reserve(int(data.test_vectors.size()));
    for (const auto &values : data.test_vectors) {
        QByteArray bits;
        bits.reserve(int(values.size()));
        for (int bit : values) bits.append(char('0' + bit));
        vectors.append(bits);
    }
    model->replaceVectors(vectors);
    review = false;
    filePath = qca ? QString() : path;
    table->clearSelection();
    table->scrollToTop();
    table->horizontalScrollBar()->setValue(0);
    updateTitle();
    updateActions();
    if (qca) showMessage(tr("Imported from QCADesigner. Save As writes an iFCN .vt file."));
}

bool Typewindow::saveAs()
{
    if (!model->vectorCount()) return false;
    QFileDialog picker(isVisible() ? this : parentWidget(), tr("Save Input Vectors"), filePath, tr("Input vectors (*.vt)"));
    picker.setAcceptMode(QFileDialog::AcceptSave);
    picker.setDefaultSuffix("vt");
    if (picker.exec() != QDialog::Accepted) return false;
    const auto path = picker.selectedFiles().value(0);
    if (path.isEmpty()) return false;
    QSaveFile file(path);
    bool saved = file.open(QIODevice::WriteOnly | QIODevice::Text);
    if (saved) {
        QTextStream out(&file);
        out.setCodec("UTF-8");
        out << QStringList::fromVector(model->inputs()).join(", ") << '\n';
        for (const auto &bits : model->vectors()) {
            for (int row = 0; row < bits.size(); ++row) {
                if (row) out << ", ";
                out << bits.at(row);
            }
            out << '\n';
        }
        out.flush();
        saved = out.status() == QTextStream::Ok && file.commit();
    }
    if (!saved) {
        QMessageBox::warning(this, tr("Save Failed"), tr("Could not write to %1.\n%2")
                             .arg(QDir::toNativeSeparators(path), file.errorString()));
        return false;
    }
    filePath = path;
    model->history()->setClean();
    updateTitle();
    showMessage(tr("Saved %1").arg(QFileInfo(path).fileName()));
    return true;
}

bool Typewindow::maybeSave()
{
    if (!isWindowModified()) return true;
    if (!model->vectorCount())
        return QMessageBox::question(isVisible() ? this : parentWidget(), tr("Input Vectors"),
            tr("Discard the empty vector table?"), QMessageBox::Discard | QMessageBox::Cancel) == QMessageBox::Discard;
    const auto choice = QMessageBox::question(isVisible() ? this : parentWidget(), tr("Input Vectors"),
        tr("Save the edited input vectors for %1?").arg(designName.isEmpty() ? tr("Untitled") : designName),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    return choice == QMessageBox::Discard || (choice == QMessageBox::Save && saveAs());
}
