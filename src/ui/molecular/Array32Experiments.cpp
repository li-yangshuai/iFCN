#include "Array32Experiments.h"

#include "molecular/Array32.h"
#include "molecular/Array32Compiler.h"
#include "molecular/Array32Logic.h"
#include "molecular/Array32Replay.h"
#include "ui/UiScale.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QClipboard>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QThread>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>
#include <numeric>
#include <random>

namespace
{
using namespace mol::fpga;

QString number(qint64 n)
{
    return QLocale().toString(n);
}

quint32 mask(int width)
{
    return width == 32 ? ~quint32(0) : (quint32(1) << width) - 1;
}

// The archived stimulus uses Python Random(integer), whose MT19937 initialization
// differs from std::mt19937(integer). Supply the equivalent single-key seed
// sequence to the standard engine so the 32-lane experiment also works offline.
struct StreamSeed {
    using result_type = quint32;
    quint32 key;

    template <class It> void generate(It first, It last) const
    {
        const int n = int(last - first);
        const auto mix = [](quint32 value) { return value ^ (value >> 30); };
        first[0] = 19650218u;
        for (int i = 1; i < n; ++i)
            first[i] = quint32(1812433253u * mix(first[i - 1]) + i);
        int i = 1;
        for (int k = 0; k < 2 * n - 1; ++k) {
            const auto factor = k < n ? 1664525u : 1566083941u;
            first[i] = quint32((first[i] ^ (mix(first[i - 1]) * factor)) + (k < n ? key : -quint32(i)));
            if (++i == n) {
                first[0] = first[n - 1];
                i = 1;
            }
        }
        first[0] = 0x80000000u;
    }
};

constexpr int guard = 128;
QVector<quint32> stimulus(const Program &program, bool repeat)
{
    // Reproduce nexys_replay/extended/verify.py, including both unscored
    // guards. The first four benchmarks use the shuffled truth table once.
    const int width = program.inputs.size();
    const bool current = program.name.isEmpty();
    const bool original =
        program.name == "c17" || program.name == "mux41" || program.name == "fa" || program.name == "parity16";
    const int combinations = width <= 16 ? 1 << width : 0;
    const int count = original ? combinations : qMax(4096, combinations);
    StreamSeed seed{20261212u};
    std::mt19937 rng(seed);
    const auto draw = [&](quint32 limit) -> quint32 {
        if (!limit)
            return rng(); // full 32-bit input
        const int shift = qCountLeadingZeroBits(limit);
        quint32 value;
        do {
            value = rng() >> shift;
        } while (value >= limit);
        return value;
    };
    QVector<quint32> words(count + 2 * guard);
    auto *values = words.data() + guard;
    const auto shuffle = [&](int n) {
        for (int i = n - 1; i > 0; --i)
            std::swap(values[i], values[draw(i + 1)]);
    };
    const quint32 limit = current ? 0u : mask(width) + 1u;
    if (current) {
        // Port labels can outlive a manual reroute. For the current design
        // sweep the low 12..16 bits once and drive every remaining physical
        // PI with the same independent stream used for unlabeled designs.
        std::iota(values, values + count, 0u);
        rng.seed(quint32(count));
        shuffle(count);
        rng.seed(seed);
        for (int i = 0; i < count; ++i)
            values[i] |= rng() & ~quint32(count - 1);
    } else {
        std::iota(values, values + combinations, 0u);
        shuffle(combinations);
        for (int i = combinations; i < count; ++i)
            values[i] = draw(limit);
    }
    if (repeat) {
        seed.key = 34120u;
        rng.seed(seed);
        shuffle(count);
    }
    for (int i = 0; i < guard; ++i)
        words[i] = draw(limit);
    for (int i = 0; i < guard; ++i)
        values[count + i] = draw(limit);
    if (program.name == "mux41")
        for (auto &word : words)
            word = (word & 30u) | ((word & 1u) << 5) | (word >> 5);
    return words;
}

struct Series {
    QVector<quint32> words;
    int first = -1, frames = 0, bits = 0;
};

struct Timing {
    QVector<quint32> inputs, expected;
    QVector<Series> series;
    QVector<int> errors;
    QStringList outputs;
};

Timing compare(const Program &program, bool repeat, const std::atomic_bool &stop)
{
    const auto words = stimulus(program, repeat);
    const int count = words.size() - 2 * guard;
    const bool current = program.name.isEmpty();
    const auto outputs = mask(current || program.outputs.isEmpty() ? 32 : program.outputs.size());
    auto shortest = program.unmatched;
    auto aligned = program.matched;
    if (current) {
        shortest = aligned;
        const auto &pins = array32().controls;
        for (int i = 0; i < pins.size(); ++i)
            if (pins[i].startsWith('L') && !pins[i].contains("_cfg"))
                setBit(shortest, i, true); // tap 11 = 50 cycles
        alignArray32Delays(aligned);
    }
    Timing result;
    result.outputs = program.outputs;
    result.inputs = words.mid(guard, count);
    result.expected.reserve(count);
    for (auto word : result.inputs) {
        if (stop)
            return {};
        result.expected.append(evaluateArray32(aligned, word) & outputs);
    }
    QVector<QByteArray> configs{shortest, aligned};
    if (current)
        configs.append(program.matched);
    for (int j = 0; j < configs.size(); ++j) {
        const int prior = configs.indexOf(configs[j]);
        if (prior < j) {
            result.series.append(result.series.at(prior));
            continue;
        }
        Series line;
        line.words = replayArray32(configs[j], words, &stop).mid(guard, count);
        for (int i = 0; i < count; ++i) {
            line.words[i] &= outputs;
            const auto diff = line.words[i] ^ result.expected[i];
            if (diff) {
                if (line.first == -1)
                    line.first = i;
                ++line.frames;
                line.bits += qPopulationCount(diff);
            }
        }
        result.series.append(std::move(line));
    }
    for (int i = 0; i < count; ++i)
        for (const auto &line : result.series)
            if (line.words[i] != result.expected[i]) {
                result.errors.append(i);
                break;
            }
    return result;
}

// Virtualize the trace. The parity case alone contains 65,536 frames.
class Trace final : public QAbstractTableModel
{
public:
    Timing dataSet;
    QStringList headings;
    bool errorsOnly = false;

    explicit Trace(QObject *parent) : QAbstractTableModel(parent) {}
    void reset(Timing data, QStringList labels)
    {
        beginResetModel();
        dataSet = std::move(data);
        headings = std::move(labels);
        endResetModel();
    }
    void filter(bool checked)
    {
        beginResetModel();
        errorsOnly = checked;
        endResetModel();
    }
    int frame(int row) const { return errorsOnly ? dataSet.errors.at(row) : row; }
    int rowCount(const QModelIndex & = {}) const override
    {
        return errorsOnly ? dataSet.errors.size() : dataSet.inputs.size();
    }
    int columnCount(const QModelIndex & = {}) const override { return headings.size(); }
    QVariant headerData(int section, Qt::Orientation side, int role) const override
    {
        return side == Qt::Horizontal && role == Qt::DisplayRole ? QVariant(headings.value(section))
                                                                 : QVariant();
    }
    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid())
            return {};
        const int i = frame(index.row()), col = index.column();
        if (role == Qt::TextAlignmentRole)
            return int(Qt::AlignCenter);
        if (col >= 4 && dataSet.series[col - 4].words[i] != dataSet.expected[i]) {
            if (role == Qt::ForegroundRole)
                return QColor(UiScale::isDark() ? "#ff9386" : "#b11f32");
            if (role == Qt::FontRole) {
                QFont font;
                font.setBold(true);
                return font;
            }
        }
        if (role != Qt::DisplayRole)
            return {};
        if (col < 2)
            return QString::number(i + (col ? array32().latency : 0));
        const auto value = col == 2   ? dataSet.inputs[i]
                           : col == 3 ? dataSet.expected[i]
                                      : dataSet.series[col - 4].words[i];
        return QString::number(value, 16).toUpper().rightJustified(8, '0');
    }
};

QLabel *textLabel(const QString &text = {})
{
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

void styleTable(QTableView *view)
{
    view->setAlternatingRowColors(true);
    view->setShowGrid(false);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setWordWrap(false);
    view->verticalHeader()->hide();
    view->verticalHeader()->setDefaultSectionSize(view->fontMetrics().height() + 12);
    view->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
}

void fitColumns(QTableView *view)
{
    auto *header = view->horizontalHeader();
    const auto metrics = header->fontMetrics();
    int width = metrics.horizontalAdvance("00000000");
    const auto *model = view->model();
    for (int col = 0; col < model->columnCount(); ++col) {
        width = qMax(width, metrics.horizontalAdvance(model->headerData(col, Qt::Horizontal).toString()));
        for (int row = 0; row < qMin(4, model->rowCount()); ++row)
            width = qMax(width, metrics.horizontalAdvance(model->index(row, col).data().toString()));
    }
    header->setMinimumSectionSize(width + 18);
}

void fitSummary(QTableWidget *summary)
{
    const auto *bar = summary->horizontalScrollBar();
    summary->setFixedHeight(summary->horizontalHeader()->sizeHint().height() +
                            summary->verticalHeader()->length() + 2 * summary->frameWidth() +
                            (bar->maximum() > 0 ? bar->sizeHint().height() : 0));
}

void setup(QTableWidget *view, const QStringList &headers)
{
    view->setRowCount(0);
    view->setColumnCount(headers.size());
    view->setHorizontalHeaderLabels(headers);
    fitColumns(view);
}

void addRow(QTableWidget *view, const QStringList &values)
{
    const int row = view->rowCount();
    view->insertRow(row);
    for (int col = 0; col < values.size(); ++col) {
        auto *item = new QTableWidgetItem(values[col]);
        item->setTextAlignment(Qt::AlignCenter);
        item->setToolTip(values[col]);
        view->setItem(row, col, item);
    }
}

struct Page {
    QWidget *widget = new QWidget;
    QVBoxLayout *layout = new QVBoxLayout(widget);
    QHBoxLayout *choices = new QHBoxLayout;
    QComboBox *circuit = new QComboBox;
    QPushButton *run = new QPushButton;
    QLabel *help = textLabel();
    QLabel *result = textLabel();
    QTableWidget *summary = new QTableWidget;
    QHBoxLayout *heading = new QHBoxLayout;
    QLabel *detail = textLabel();
    QTableView *table = nullptr;
};

struct Job {
    std::atomic_bool stop{false};
    Timing timing;
    QJsonObject report;
    QString error;
};

class Experiments final : public QDialog
{
    Program current;
    QTabWidget *tabs = new QTabWidget;
    Page timing, scale;
    QComboBox *order = new QComboBox;
    QCheckBox *errors = new QCheckBox;
    Trace *trace = new Trace(this);
    QComboBox *mode = new QComboBox;
    QSpinBox *batch = new QSpinBox;
    QLabel *batchLabel = new QLabel(tr("Batch size"));
    QTableWidget *routes = new QTableWidget;
    QJsonObject schedule;
    QProgressBar *progress = new QProgressBar;
    QPushButton *copy = new QPushButton(tr("Copy Markdown"));
    QPushButton *cancel = new QPushButton(tr("Cancel"));
    QThread *worker = nullptr;
    std::shared_ptr<Job> active;

    void makePage(Page &page, const QString &title, const QString &prefix, QTableView *table)
    {
        tabs->addTab(page.widget, title);
        page.table = table;
        page.circuit->setObjectName(prefix + "Circuit");
        page.circuit->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        page.circuit->setMinimumContentsLength(5);
        page.choices->addWidget(page.circuit, 1);
        page.run->setObjectName(prefix + "Run");
        page.choices->addWidget(page.run);
        page.result->setObjectName(prefix + "Result");
        auto font = page.result->font();
        font.setBold(true);
        page.result->setFont(font);
        page.summary->setObjectName(prefix + "Summary");
        page.table->setObjectName(prefix + "Details");
        styleTable(page.summary);
        connect(page.summary->horizontalScrollBar(), &QScrollBar::rangeChanged, this,
                [table = page.summary] { fitSummary(table); });
        styleTable(page.table);
        page.layout->addLayout(page.choices);
        page.layout->addWidget(page.help);
        page.layout->addWidget(page.result);
        page.layout->addWidget(page.summary);
        page.heading->addWidget(page.detail, 1);
        page.layout->addLayout(page.heading);
        page.layout->addWidget(table, 1);
        connect(page.circuit, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, &page] { clear(page); });
        connect(page.run, &QPushButton::clicked, this, [this, &page] { run(page); });
    }

    void canCopy()
    {
        const Page &page = tabs->currentIndex() == 0 ? timing : scale;
        copy->setEnabled(!worker && !page.summary->isHidden() && page.summary->rowCount() > 0);
    }

    void copyTable()
    {
        const bool small = tabs->currentIndex() == 0;
        const Page &page = small ? timing : scale;
        const auto *table = page.summary;
        QStringList lines;
        auto title = QString("**%1** · %2")
                         .arg(page.circuit->currentText(), small ? order->currentText() : mode->currentText());
        if (!small && mode->currentIndex() == 1)
            title += " · " + tr("Batch size") + " " + QString::number(batch->value());
        lines << title << page.result->text() << "";
        for (int row = -1; row < table->rowCount(); ++row) {
            QStringList values, rules;
            for (int col = 0; col < table->columnCount(); ++col) {
                const auto *cell = row < 0 ? table->horizontalHeaderItem(col) : table->item(row, col);
                values << cell->text().replace("|", "\\|");
                rules << (col ? "---:" : "---");
            }
            lines << "| " + values.join(" | ") + " |";
            if (row < 0)
                lines << "| " + rules.join(" | ") + " |";
        }
        if (!small)
            lines << "" << page.detail->text() << page.result->toolTip();
        lines << "" << tr("Digital simulation only. No hardware readback.");
        QApplication::clipboard()->setText(lines.join('\n'));
    }

    void clear(Page &page)
    {
        page.result->clear();
        page.result->setToolTip({});
        page.summary->hide();
        canCopy();
        page.detail->clear();
        page.detail->setToolTip({});
        if (&page == &timing) {
            // Reset before toggling the filter, which selects and describes a frame.
            trace->reset({}, trace->headings);
            errors->setChecked(false);
            errors->setEnabled(false);
        } else {
            schedule = {};
            routes->setRowCount(0);
        }
    }

    void makeTiming()
    {
        timing.run->setText(tr("Compare delays"));
        timing.circuit->setAccessibleName(tr("32-lane circuit"));
        timing.choices->addWidget(new QLabel(tr("Circuit")));
        auto *view = new QTableView;
        view->setModel(trace);
        makePage(timing, tr("32 lanes · Frame timing"), "timing", view);
        timing.detail->setObjectName("timingFrameStatus");
        timing.circuit->addItem(tr("Current design"));
        int selected = current.matched == blankArray32() ? 1 : 0;
        for (const auto &p : array32().programs) {
            timing.circuit->addItem(p.name, p.name);
            if (p.matched == current.matched)
                selected = timing.circuit->count() - 1;
        }
        timing.circuit->setCurrentIndex(selected);
        order->setObjectName("timingOrder");
        order->setAccessibleName(tr("Input order"));
        order->addItems({tr("Original order"), tr("Shuffled repeat")});
        order->setToolTip(
            tr("Both groups replay the same input set. Each has 128 guard frames on either side."));
        timing.choices->insertWidget(2, order);
        timing.help->setText(
            tr("Static logic vs. SIM(7) at k + %1 · Shortest taps 50 cycles · Aligned taps 50 or 58 cycles")
                .arg(array32().latency));
        errors->setText(tr("Mismatches only"));
        errors->setObjectName("timingErrorsOnly");
        timing.heading->addWidget(errors);
        view->setToolTip(
            tr("Hexadecimal words in physical pin order. PI0 and PO0 are the least significant bits."));
        connect(order, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { clear(timing); });
        connect(errors, &QCheckBox::toggled, this, [this](bool on) {
            trace->filter(on);
            selectFirstError();
        });
        connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
                [this](QModelIndex index) { describe(index); });
        connect(timing.summary, &QTableWidget::cellClicked, this, [this](int row, int) {
            const int first = trace->dataSet.series.at(row).first;
            if (first >= 0)
                timing.table->selectRow(errors->isChecked() ? trace->dataSet.errors.indexOf(first) : first);
        });
        clear(timing);
    }

    void selectFirstError()
    {
        if (trace->rowCount())
            timing.table->selectRow(trace->errorsOnly ? 0 : trace->dataSet.errors.value(0));
    }

    void describe(QModelIndex index)
    {
        if (!index.isValid())
            return;
        const auto &t = trace->dataSet;
        int k = trace->frame(index.row());
        quint32 diff = 0;
        for (const auto &line : t.series)
            diff |= line.words[k] ^ t.expected[k];
        if (!diff) {
            timing.detail->setText(tr("Frame %1 · All outputs match").arg(k));
            timing.detail->setToolTip({});
            return;
        }
        QStringList pins;
        for (int bit = 0; bit < 32; ++bit) {
            if (!(diff & (quint32(1) << bit)))
                continue;
            const QString pin = "PO" + QString::number(bit);
            pins << (t.outputs.value(bit).isEmpty() ? pin : pin + " (" + t.outputs[bit] + ")");
        }
        const auto label = tr("Frame %1 · Mismatch on %2").arg(k).arg(pins.join(", "));
        timing.detail->setText(timing.detail->fontMetrics().elidedText(
            label, Qt::ElideRight, qMax(180, timing.widget->width() - errors->sizeHint().width() - 46)));
        timing.detail->setToolTip(label);
    }

    void showTiming(Timing result)
    {
        setup(timing.summary,
              {tr("Tap setting"), tr("Frames"), tr("Wrong frames"), tr("Wrong bits"), tr("First mismatch")});
        QStringList names{tr("Shortest"), tr("Aligned taps")};
        const bool current = result.series.size() == 3;
        if (current)
            names.append(tr("As edited"));
        const auto total = number(result.inputs.size());
        for (int i = 0; i < names.size(); ++i) {
            const auto &line = result.series.at(i);
            addRow(timing.summary, {names[i], total, number(line.frames), number(line.bits),
                                    line.first < 0 ? QStringLiteral("—") : QString::number(line.first)});
        }
        timing.result->setText(
            tr("%1 frames checked · %2 → %3 wrong frames after alignment")
                .arg(total, number(result.series[current ? 2 : 0].frames), number(result.series[1].frames)));
        trace->reset(std::move(result),
                     QStringList{tr("Frame k"), tr("Read cycle"), tr("PI (hex)"), tr("Expected")} + names);
        fitColumns(timing.table);
        errors->setEnabled(!trace->dataSet.errors.isEmpty());
        selectFirstError();
    }

    void makeScale()
    {
        scale.run->setText(tr("Replay"));
        mode->setObjectName("routingMode");
        mode->setAccessibleName(tr("Routing experiment"));
        mode->addItems({tr("Single pass"), tr("Multiple passes"), tr("Remap baseline")});
        scale.choices->addWidget(mode);
        scale.circuit->setAccessibleName(tr("2,048-lane circuit"));
        makePage(scale, tr("2,048 lanes · Routing and reuse"), "routing", routes);
        batch->setObjectName("routingBatch");
        batch->setRange(1, 1000000);
        batch->setValue(4096);
        batch->setAccessibleName(batchLabel->text());
        batchLabel->setBuddy(batch);
        batch->setToolTip(
            tr("Batch size changes the transfer estimate. Verification always uses 4,096 frames."));
        scale.choices->insertWidget(2, batchLabel);
        scale.choices->insertWidget(3, batch);
        connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateMode(); });
        connect(batch, QOverload<int>::of(&QSpinBox::valueChanged), this, [this] {
            if (!schedule.isEmpty())
                showCost();
        });
        updateMode();
    }

    void updateMode()
    {
        const bool multi = mode->currentIndex() == 1;
        const bool remap = mode->currentIndex() == 2;
        const auto previous = scale.circuit->currentData();
        scale.run->setText(remap ? tr("Remap") : tr("Replay"));
        batch->setVisible(multi);
        batchLabel->setVisible(multi);
        scale.circuit->clear();
        const QStringList names =
            multi ? QStringList{"sin", "sqrt", "div", "hyp", "log2", "max", "multiplier", "square", "voter"}
                  : QStringList{"c432",  "c499",  "c880",  "c1355",     "c1908",    "c2670", "c3540",
                                "c5315", "c6288", "c7552", "adder",     "arbiter",  "bar",   "cavlc",
                                "ctrl",  "dec",   "i2c",   "int2float", "priority", "router"};
        for (const auto &name : names)
            scale.circuit->addItem((!multi && name.at(1).isDigit() ? "ISCAS85 · " : "EPFL · ") + name, name);
        const int restore = scale.circuit->findData(previous);
        if (restore >= 0)
            scale.circuit->setCurrentIndex(restore);
        scale.help->setText(
            remap ? tr("Start from the saved baseline, repair routes and minimize crossings with VNS. "
                       "The new result may differ from the paper.")
            : multi
                ? tr("Replay saved schedules against Verilog. Batch size changes only the transfer estimate.")
                : tr("Check two saved placements against Verilog. Replay uses the existing routes without "
                     "remapping."));
        setup(routes, multi ? QStringList{tr("Packed group"), tr("Passes"), tr("Inputs"), tr("Outputs"),
                                          tr("Peak sites")}
                            : QStringList{tr("Row"), tr("Baseline switches"), tr("Proposed switches"),
                                          tr("Baseline crossings"), tr("Proposed crossings")});
        if (remap) {
            routes->horizontalHeaderItem(2)->setText(tr("New switches"));
            routes->horizontalHeaderItem(4)->setText(tr("New crossings"));
        }
        clear(scale);
    }

    // One initial configuration plus subsequent changes. Varying the
    // batch size leaves the replay, partitioning and pin counts intact.
    void showCost()
    {
        const qint64 image = schedule["image_bits"].toInt();
        const auto total = [&](const QJsonObject &row, int index) {
            const auto bits =
                image * (row["changes"].toInt() + 1) + qint64(batch->value()) * row["io_bits"].toInt();
            auto *cell = scale.summary->item(index, 4);
            cell->setText(number(bits));
            cell->setToolTip(cell->text());
            return bits;
        };
        const auto saved =
            total(schedule["baseline"].toObject(), 0) - total(schedule["proposed"].toObject(), 1);
        QString cost = saved > 0   ? tr("Packing saves %1 bits").arg(number(saved))
                       : saved < 0 ? tr("Packing adds %1 bits").arg(number(-saved))
                                   : tr("Both schedules transfer the same number of bits");
        if (!schedule["break_even"].isNull())
            cost += tr(" · Fewer bits through batch size %1").arg(number(schedule["break_even"].toInt()));
        scale.detail->setText(cost + "\n" + tr("Totals include the initial load. Changes exclude it."));
        fitColumns(scale.summary);
    }

    void showScale(const QJsonObject &report)
    {
        const auto base = report["baseline"].toObject(), best = report["proposed"].toObject();
        const auto metric = [](const QJsonObject &obj, const QString &key) {
            return number(qint64(obj[key].toDouble()));
        };
        const QString verdict = tr("%1 frames checked · %2 mismatches · %3 inputs · %4 outputs")
                                    .arg(metric(report, "frames"), metric(report, "mismatches"),
                                         metric(report, "inputs"), metric(report, "outputs"));
        scale.result->setToolTip(
            tr("Input seed %1 · RTL SHA-256 %2")
                .arg(QString::number(report["seed"].toInt()), report["rtl_sha256"].toString()));
        if (report["mode"] == "single") {
            setup(scale.summary, {tr("Placement"), tr("Logic LUTs"), tr("Relays"), tr("Constants"),
                                  tr("Switches"), tr("Crossings")});
            const auto append = [&](const QString &label, const QJsonObject &obj) {
                addRow(scale.summary,
                       {label, metric(obj, "logic_luts"), metric(obj, "relay_luts"),
                        metric(obj, "constant_luts"), metric(obj, "switches"), metric(obj, "crossings")});
            };
            append(tr("Baseline"), base);
            append(mode->currentIndex() == 2 ? tr("Remapped") : tr("Proposed"), best);
            scale.result->setText(verdict + tr(" · Read cycle %1").arg(metric(report, "read_cycle")));
            const auto delta = report["saved_crossings"].toInt();
            const auto difference = delta > 0   ? tr("%1 fewer crossings (%2%)")
                                    : delta < 0 ? tr("%1 more crossings (%2%)")
                                                : tr("Crossing count unchanged");
            auto message = difference;
            if (delta)
                message = difference.arg(number(qAbs(delta)),
                                         QLocale().toString(qAbs(report["saved_percent"].toDouble()), 'f', 2));
            message += tr(" · Row 74 routes the outputs");
            const auto remap = report["remap"].toObject();
            if (!remap.isEmpty()) {
                message += tr("\nCandidates %1 · Accepted moves %2 · Search seed %3")
                               .arg(metric(remap, "checks"), metric(remap, "moves"), metric(remap, "seed"));
            }
            scale.detail->setText(message);
            const auto a = base["rows"].toArray(), b = best["rows"].toArray();
            for (int r = 0; r < a.size(); ++r) {
                const auto before = a[r].toObject(), after = b[r].toObject();
                addRow(routes, {QString::number(r), metric(before, "switches"), metric(after, "switches"),
                                metric(before, "crossings"), metric(after, "crossings")});
            }
        } else {
            setup(scale.summary, {tr("Schedule"), tr("Configurations"), tr("Changes"), tr("I/O bits per frame"),
                                  tr("Total bits")});
            const auto append = [&](const QString &label, const QJsonObject &obj) {
                addRow(scale.summary, {label, metric(obj, "configs"), metric(obj, "changes"),
                                       metric(obj, "io_bits"), metric(obj, "total_bits")});
            };
            append(tr("Reuse"), base);
            append(tr("Packed"), best);
            scale.result->setText(verdict + tr(" · %1 passes").arg(metric(report, "passes")));
            schedule = report;
            showCost();
            int group = 1;
            for (const auto interval : report["intervals"].toArray()) {
                const auto obj = interval.toObject();
                const int start = obj["start"].toInt() + 1, last = obj["stop"].toInt();
                const auto range =
                    start == last ? QString::number(start) : QString("%1–%2").arg(start).arg(last);
                addRow(routes, {QString::number(group++), range, metric(obj, "inputs"), metric(obj, "outputs"),
                                metric(obj, "peak")});
            }
        }
    }

    void busy(Page &page, bool running)
    {
        tabs->setTabEnabled(&page == &timing ? 1 : 0, !running);
        page.circuit->setEnabled(!running);
        page.run->setEnabled(!running);
        mode->setEnabled(!running);
        batch->setEnabled(!running);
        order->setEnabled(!running);
        progress->setVisible(running);
        cancel->setEnabled(running);
        cancel->setVisible(running);
    }

    void run(Page &page)
    {
        if (worker)
            return;
        clear(page);
        busy(page, true);
        const bool remap = &page == &scale && mode->currentIndex() == 2;
        page.result->setText(
            (remap ? tr("Remapping %1…") : tr("Replaying %1…")).arg(page.circuit->currentText()));
        const int index = timing.circuit->currentIndex();
        const auto program = index > 0 ? array32().programs.at(index - 1) : current;
        const auto name = scale.circuit->currentData().toString();
        const auto job = active = std::make_shared<Job>();
        worker = QThread::create([job, program, name, remap, n = batch->value(),
                                  repeat = order->currentIndex() == 1, small = &page == &timing] {
            try {
                if (small)
                    job->timing = compare(program, repeat, job->stop);
                else if (remap)
                    job->report = remapArrayExperiment(name, &job->stop);
                else
                    job->report = runArrayExperiment(name, n, &job->stop);
            } catch (const std::exception &e) {
                job->error = QString::fromUtf8(e.what());
            }
        });
        connect(worker, &QThread::finished, this, [this, job, &page] {
            worker->deleteLater();
            worker = nullptr;
            active.reset();
            busy(page, false);
            if (job->stop || !job->error.isEmpty()) {
                page.result->setText(job->stop ? tr("Experiment canceled.") : job->error);
                return;
            }
            if (&page == &timing)
                showTiming(std::move(job->timing));
            else
                showScale(job->report);
            page.summary->show();
            canCopy();
            fitColumns(page.summary);
            fitSummary(page.summary);
        });
        worker->setParent(this);
        worker->start();
    }

public:
    Experiments(QWidget *parent, const QByteArray &bits, const QStringList &inputs, const QStringList &outputs)
        : QDialog(parent), current{QString(), inputs, outputs, bits, {}}
    {
        setObjectName("arrayExperiments");
        setWindowTitle(tr("FPGA Experiments"));
        setAttribute(Qt::WA_DeleteOnClose);
        auto *layout = new QVBoxLayout(this);
        tabs->setObjectName("experimentTabs");
        makeTiming();
        makeScale();
        layout->addWidget(tabs, 1);
        auto *footer = new QHBoxLayout;
        auto *close = new QPushButton(tr("Close"));
        progress->setRange(0, 0);
        progress->hide();
        cancel->setObjectName("experimentCancel");
        cancel->hide();
        copy->setObjectName("experimentCopy");
        connect(copy, &QPushButton::clicked, this, [this] { copyTable(); });
        connect(tabs, &QTabWidget::currentChanged, this, [this] { canCopy(); });
        footer->addWidget(textLabel(tr("Digital simulation only. No hardware readback.")), 1);
        footer->addWidget(copy);
        footer->addWidget(progress);
        footer->addWidget(cancel);
        footer->addWidget(close);
        layout->addLayout(footer);
        connect(close, &QPushButton::clicked, this, &QDialog::reject);
        connect(cancel, &QPushButton::clicked, this, [this] {
            if (active)
                active->stop = true;
            cancel->setEnabled(false);
        });
        resize(UiScale::windowSize(parent, {860, 610}));
        run(timing);
    }

    ~Experiments() override
    {
        if (worker) {
            active->stop = true;
            worker->wait();
        }
    }
};
} // namespace

void showArray32Experiments(QWidget *parent, const QByteArray &bits, const QStringList &inputs,
                            const QStringList &outputs)
{
    auto *dialog = new Experiments(parent, bits, inputs, outputs);
    dialog->open();
}
