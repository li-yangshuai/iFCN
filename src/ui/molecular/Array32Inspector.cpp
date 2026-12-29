#include "Array32Editor.h"
#include "Array32Schematic.h"
#include "molecular/Array32.h"
#include "molecular/Array32Logic.h"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

using namespace mol::fpga;

namespace
{
int control(const QString &name)
{
    return array32().controls.indexOf(name);
}

int switchMode(const QByteArray &bits, const QString &name)
{
    // Physical switch labels use u (upper output) first and v second.
    return 2 * bit(bits, control(name + "_u")) + bit(bits, control(name + "_v"));
}

QStringList modes()
{
    return {QObject::tr("00  Straight"), QObject::tr("01  Upper to both"), QObject::tr("10  Lower to both"),
            QObject::tr("11  Swap")};
}

QString functionLabel(int truth)
{
    return "0x" + QString::number(truth, 16).toUpper() + "   " + ArrayUi::functionName(truth);
}

QLabel *label(const QString &text, bool heading = false)
{
    auto *item = new QLabel(text);
    item->setTextFormat(Qt::PlainText);
    item->setWordWrap(true);
    if (heading) {
        auto font = item->font();
        font.setBold(true);
        item->setFont(font);
    }
    return item;
}

// A wheel gesture in the scrollable inspector must not program a LUT.
class Field final : public QComboBox
{
public:
    explicit Field(const QString &id)
    {
        setObjectName(id);
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setFocusPolicy(Qt::StrongFocus);
    }

    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};
} // namespace

void Array32Editor::setTruth(int truth)
{
    const auto &all = array32().blocks;
    if (selected < 0 || selected >= all.size() || all[selected].kind != "lut" || truth < 0 || truth > 15)
        return;
    const auto &name = all[selected].name;
    auto bits = state.bits;
    for (int i = 0; i < 4; ++i)
        setBit(bits, control(name + "_cfg" + QString::number(i)), (truth >> i) & 1);
    change(bits, tr("Program %1").arg(name));
}

void Array32Editor::setSwitch(int mode)
{
    const auto &all = array32().blocks;
    if (selected < 0 || selected >= all.size() || all[selected].kind != "sw" || mode < 0 || mode > 3)
        return;
    const auto &name = all[selected].name;
    auto bits = state.bits;
    setBit(bits, control(name + "_u"), mode & 2);
    setBit(bits, control(name + "_v"), mode & 1);
    updateRouteDelays(bits, state.bits);
    change(bits, tr("Set switch %1").arg(name));
}

void Array32Editor::refreshInspector()
{
    // Edits rebuild this panel during the originating control's signal.
    // Detach the old tree immediately and let Qt retire it after delivery.
    while (auto *item = properties->takeAt(0)) {
        if (auto *old = item->widget()) {
            old->hide();
            old->setParent(nullptr);
            old->deleteLater();
        }
        delete item;
    }
    auto *panel = new QWidget;
    panel->setObjectName("array32Properties");
    auto *box = new QVBoxLayout(panel);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(6);
    properties->addWidget(panel);
    properties->addStretch();

    const auto &blocks = array32().blocks;
    const Block *part = selected >= 0 && selected < blocks.size() ? &blocks[selected] : nullptr;
    const bool po = !part && selectedOutput >= 0 && selectedOutput < 32;
    if (!part && !po) {
        box->addWidget(label(tr("Select a LUT, switch or output to inspect its connections.")));
        return;
    }
    const int bank = po ? 4 : part->bank;
    const QString name = po ? ArrayUi::destinationName(bank, selectedOutput) : part->name;
    if (po) {
        const int value = (evaluateArray32(state.bits, state.inputs) >> selectedOutput) & 1u;
        const auto signal = state.outputNames.value(selectedOutput);
        const auto title = signal.isEmpty() ? name : name + "  " + signal;
        auto *heading = label(tr("%1  ·  Output %2").arg(title).arg(value), true);
        heading->setToolTip(title);
        heading->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        box->addWidget(heading);
    } else if (part->kind == "lut") {
        box->addWidget(label(tr("%1  ·  LUT2").arg(name), true));
        const int truth = ArrayUi::truthTable(state.bits, name);
        auto *function = new Field("lutFunction");
        for (int i = 0; i < 16; ++i)
            function->addItem(functionLabel(i), i);
        function->setCurrentIndex(truth);
        function->setAccessibleName(tr("LUT function"));
        connect(function, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &Array32Editor::setTruth);
        box->addWidget(function);

        auto *table = new QGridLayout;
        table->setSpacing(3);
        box->addLayout(table);
        for (int row = 0; row < 3; ++row)
            table->addWidget(label(QString("BAQ").mid(row, 1), true), row, 0, Qt::AlignCenter);
        for (int i = 0; i < 4; ++i) {
            table->setColumnStretch(i + 1, 1);
            table->addWidget(new QLabel(QString::number(i >> 1)), 0, i + 1, Qt::AlignCenter);
            table->addWidget(new QLabel(QString::number(i & 1)), 1, i + 1, Qt::AlignCenter);
            auto *toggle = new QToolButton;
            toggle->setObjectName("lutTruth" + QString::number(i));
            toggle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            toggle->setCheckable(true);
            toggle->setChecked((truth >> i) & 1);
            toggle->setText(toggle->isChecked() ? "1" : "0");
            const auto tip = tr("Toggle Q for B = %1, A = %2").arg(i >> 1).arg(i & 1);
            toggle->setToolTip(tip);
            toggle->setAccessibleName(tip);
            connect(toggle, &QToolButton::clicked, this, [this, truth, i] { setTruth(truth ^ (1 << i)); });
            table->addWidget(toggle, 2, i + 1);
        }
        box->addWidget(label(tr("B = 0 selects A0. B = 1 selects A1.")));
    } else if (part->kind == "sw") {
        box->addWidget(label(tr("%1  ·  Switch").arg(name), true));
        const int mode = switchMode(state.bits, name);
        auto *field = new Field("switchMode");
        field->addItems(modes());
        field->setCurrentIndex(mode);
        field->setAccessibleName(tr("Switch mode"));
        connect(field, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &Array32Editor::setSwitch);
        box->addWidget(field);
        auto *row = new QHBoxLayout;
        box->addLayout(row);
        for (int mask : {2, 1}) {
            auto *toggle = new QCheckBox(mask == 2 ? tr("u · Upper") : tr("v · Lower"));
            toggle->setObjectName(mask == 2 ? "switchU" : "switchV");
            toggle->setChecked(mode & mask);
            connect(toggle, &QCheckBox::clicked, this, [this, mode, mask] { setSwitch(mode ^ mask); });
            row->addWidget(toggle);
        }
        box->addWidget(
            label(tr("Checked outputs use the opposite input. Changing a switch realigns LUT delays.")));
    } else {
        box->addWidget(label(tr("%1  ·  Fixed crossover").arg(name), true));
        box->addWidget(
            label(tr("The two tracks exchange positions in 32 cycles. This crossover has no control bits.")));
    }

    if (po || part->kind == "lut") {
        auto *grid = new QGridLayout;
        grid->setHorizontalSpacing(5);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(1, 1);
        grid->addWidget(label(tr("Source"), true), 0, 1);
        if (!po)
            grid->addWidget(label(tr("Cycles"), true), 0, 2);
        box->addLayout(grid);
        // The physical order A0, B, A1 differs from the logical lane order.
        const int site = po ? 0 : name.section('_', 1, 1).toInt();
        const QStringList signalsByPin = po ? QStringList{"PO"} : QStringList{"A0", "B", "A1"};
        const int offsets[] = {0, 2, 1};
        QVector<int> constants;
        for (int i = 0; i < signalsByPin.size(); ++i) {
            const QString pin = signalsByPin[i];
            const int destination = po ? selectedOutput : 4 * site + offsets[i];
            const int source = array32Source(state.bits, bank, destination);
            auto *select = new Field("source" + pin);
            for (int lane = 0; lane < 32; ++lane) {
                auto sourceLabel = ArrayUi::sourceName(bank, lane);
                if (bank == 0 && lane < state.inputNames.size())
                    sourceLabel += "  " + state.inputNames[lane];
                select->addItem(sourceLabel, lane);
            }
            select->setCurrentIndex(source);
            select->setAccessibleName(tr("Source for %1").arg(pin));
            select->setToolTip(select->currentText() + " → " + ArrayUi::destinationName(bank, destination));
            connect(select, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [this, bank, destination](int lane) { route(bank, lane, destination); });
            grid->addWidget(label(po ? name : pin), i + 1, 0);
            grid->addWidget(select, i + 1, 1);
            if (bank > 0 && source >= 8 && !constants.contains(source))
                constants << source;
            if (po)
                continue;
            const auto prefix = name + "_" + pin + "_";
            const int low = control(prefix + "0"), high = control(prefix + "1");
            const int code = bit(state.bits, low) + 2 * bit(state.bits, high);
            auto *delay = new Field("delay" + pin);
            const int delayWidth = qMax(65, delay->fontMetrics().horizontalAdvance("88") + 44);
            grid->setColumnMinimumWidth(2, delayWidth);
            delay->setFixedWidth(delayWidth);
            delay->setAccessibleName(tr("Delay for %1 in cycles").arg(pin));
            for (int tap = 3; tap >= 0; --tap)
                delay->addItem(QString::number(62 - 4 * tap), tap);
            delay->setCurrentIndex(3 - code);
            connect(delay, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [this, low, high, pin](int row) {
                        const int tap = 3 - row;
                        auto bits = state.bits;
                        setBit(bits, low, tap & 1);
                        setBit(bits, high, tap & 2);
                        change(bits, tr("Set %1 delay").arg(pin));
                    });
            grid->addWidget(delay, i + 1, 2);
        }
        for (int lane : constants) {
            const QString pad = QString("Z%1_%2").arg(bank).arg(lane);
            const int index = control(pad);
            auto *toggle = new QCheckBox(tr("Drive %1 high").arg(pad));
            toggle->setObjectName("constant" + pad);
            toggle->setChecked(bit(state.bits, index));
            toggle->setToolTip(tr("This value applies to every connection from %1.").arg(pad));
            connect(toggle, &QCheckBox::clicked, this, [this, index, pad](bool value) {
                auto bits = state.bits;
                setBit(bits, index, value);
                change(bits, tr("Set %1").arg(pad));
            });
            box->addWidget(toggle);
        }
    }
    if (part) {
        auto *show = new QPushButton(tr("Show physical layout"));
        show->setObjectName("showPhysical");
        connect(show, &QPushButton::clicked, this, [this] { showPhysical(selected); });
        box->addWidget(show);
    }
}

void Array32Editor::contextMenu(int index, QPoint pos)
{
    const auto &all = array32().blocks;
    if (index < 0 || index >= all.size())
        return;
    selectBlock(index);
    const auto &part = all[index];
    QMenu menu(this);
    menu.addSection(part.name);
    if (part.kind == "lut") {
        const int current = ArrayUi::truthTable(state.bits, part.name);
        for (int truth : {8, 14, 6, 9, 7, 1, 10, 12, 0, 15}) {
            auto *action = menu.addAction(functionLabel(truth).replace("&", "&&"));
            action->setCheckable(true);
            action->setChecked(truth == current);
            connect(action, &QAction::triggered, this, [this, truth] { setTruth(truth); });
        }
    } else if (part.kind == "sw") {
        const int current = switchMode(state.bits, part.name);
        const auto choices = modes();
        for (int mode = 0; mode < choices.size(); ++mode) {
            auto *action = menu.addAction(choices[mode]);
            action->setCheckable(true);
            action->setChecked(current == mode);
            connect(action, &QAction::triggered, this, [this, mode] { setSwitch(mode); });
        }
    }
    menu.addSeparator();
    menu.addAction(tr("Show physical layout"), this, [this, index] { showPhysical(index); });
    menu.exec(pos);
}
