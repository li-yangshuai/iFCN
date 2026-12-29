#include "Array32Editor.h"
#include "ui/UiScale.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QThread>
#include <QVBoxLayout>

namespace
{
struct Plan {
    std::atomic_bool stop{false};
    QJsonObject data;
    QString error;
};
} // namespace

void Array32Editor::planPasses()
{
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("arrayPlanDialog");
    dialog->setWindowTitle(tr("Plan Multipass Execution"));
    auto *layout = new QVBoxLayout(dialog);
    const bool yosys = useYosys->isChecked();
    auto *description = new QLabel(tr("Partition a Verilog circuit and check whether consecutive passes can "
                                      "share a configuration. This checks placement and host I/O only."));
    description->setWordWrap(true);
    layout->addWidget(description);
    auto *row = new QHBoxLayout;
    auto *target = new QComboBox;
    target->setObjectName("planArray");
    target->addItem(tr("32 lanes · 4 banks"), 32);
    target->addItem(tr("2,048 lanes · 74 banks"), 2048);
    row->addWidget(target);
    auto *choose = new QPushButton(tr("Choose Verilog…"));
    choose->setObjectName("planChoose");
    row->addWidget(choose);
    row->addStretch();
    row->addWidget(new QLabel(tr("Batch size")));
    auto *batch = new QSpinBox;
    batch->setObjectName("planBatch");
    batch->setRange(1, 1000000);
    batch->setValue(4096);
    row->addWidget(batch);
    layout->addLayout(row);
    auto *headline =
        new QLabel(yosys ? tr("Yosys + ABC synthesis") : tr("Scalar Verilog · Up to 32 inputs and outputs"));
    headline->setWordWrap(true);
    headline->setTextFormat(Qt::PlainText);
    headline->setObjectName("planSummary");
    layout->addWidget(headline);
    auto *table = new QTableWidget(0, 4);
    table->setObjectName("planConfigurations");
    table->setHorizontalHeaderLabels({tr("Configuration"), tr("Passes"), tr("Input bits"), tr("Output bits")});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    layout->addWidget(table, 1);
    auto *cost = new QLabel;
    cost->setObjectName("planCost");
    cost->setWordWrap(true);
    layout->addWidget(cost);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    auto plan = std::make_shared<Plan>();
    auto updateCost = [=] {
        const auto &data = plan->data;
        if (data.isEmpty())
            return;
        const auto bits = data["full_image_bits"].toInt();
        const auto base = qint64(bits) * (1 + data["single_kernel_changes"].toInt()) +
                          qint64(batch->value()) * data["io_bits"].toInt();
        const auto resident = qint64(bits) * (1 + data["changes"].toInt()) +
                              qint64(batch->value()) * data["full_port_bits"].toInt();
        cost->setText(tr("Separate passes  %1 bits    ·    Packed  %2 bits\n"
                         "Switch and LUT writes include the first load. Delay and constant pins are excluded.")
                          .arg(QLocale().toString(base), QLocale().toString(resident)));
    };
    connect(batch, QOverload<int>::of(&QSpinBox::valueChanged), dialog, updateCost);
    auto reset = [=] {
        plan->data = {};
        table->setRowCount(0);
        cost->clear();
        headline->clear();
    };
    connect(target, QOverload<int>::of(&QComboBox::currentIndexChanged), dialog, reset);
    connect(dialog, &QDialog::finished, dialog, [=] { plan->stop.store(true); });
    connect(choose, &QPushButton::clicked, dialog, [=] {
        const QString key = "array32/verilogDirectory";
        const auto path = QFileDialog::getOpenFileName(dialog, tr("Choose Verilog"),
                                                       UiScale::settings().value(key).toString(),
                                                       tr("Combinational Verilog (*.v *.sv)"));
        if (path.isEmpty())
            return;
        UiScale::settings().setValue(key, QFileInfo(path).absolutePath());
        const int lanes = target->currentData().toInt();
        reset();
        plan->error.clear();
        target->setEnabled(false);
        choose->setEnabled(false);
        headline->setText(tr("Checking partitions and input bindings…"));
        auto *worker = QThread::create([=] {
            try {
                QFile file(path);
                if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
                    throw std::runtime_error(file.errorString().toStdString());
                const auto source = file.read(1024 * 1024 + 1);
                if (file.error() != QFile::NoError)
                    throw std::runtime_error(file.errorString().toStdString());
                plan->data = mol::fpga::planArrayPasses(source, lanes, yosys, &plan->stop,
                                                       path.endsWith(".sv", Qt::CaseInsensitive));
            } catch (const std::exception &e) {
                plan->error = QString::fromUtf8(e.what());
            }
        });
        batch->setEnabled(false);
        connect(worker, &QThread::finished, dialog, [=] {
            if (plan->stop.load())
                return;
            batch->setEnabled(true);
            target->setEnabled(true);
            choose->setEnabled(true);
            if (!plan->error.isEmpty()) {
                headline->setText(plan->error);
                return;
            }
            const auto &data = plan->data;
            headline->setText(tr("%1 · Passes %2 · Configurations %3 · Samples checked %4")
                                  .arg(QFileInfo(path).fileName())
                                  .arg(data["segments"].toInt())
                                  .arg(data["configurations"].toInt())
                                  .arg(data["plan_samples"].toInt()));
            const auto intervals = data["intervals"].toArray();
            table->setRowCount(intervals.size());
            for (int r = 0; r < intervals.size(); ++r) {
                const auto item = intervals.at(r).toObject();
                const int first = item["start"].toInt() + 1, last = item["stop"].toInt();
                const QStringList cells{
                    QString::number(r + 1),
                    first == last ? QString::number(first) : QString("%1–%2").arg(first).arg(last),
                    QString::number(item["inputs"].toInt()), QString::number(item["outputs"].toInt())};
                for (int c = 0; c < cells.size(); ++c) {
                    auto *cell = new QTableWidgetItem(cells.at(c));
                    cell->setTextAlignment(Qt::AlignCenter);
                    table->setItem(r, c, cell);
                }
            }
            updateCost();
        });
        connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        connect(qApp, &QApplication::aboutToQuit, worker, [worker, plan] {
            plan->stop.store(true);
            worker->wait();
        });
        worker->start();
    });
    dialog->resize(UiScale::windowSize(this, {710, 480}));
    dialog->open();
}
