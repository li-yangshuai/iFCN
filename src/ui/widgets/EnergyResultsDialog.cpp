#include "EnergyResultsDialog.h"
#include "power/EnergyRun.h"
#include <QApplication>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFile>
#include <algorithm>
#include <cmath>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
QString number(double value) { return QString::number(value, 'g', 6); }

class CycleChart final : public QWidget {
    std::vector<simon::EnergyCycleDissipation> values;
public:
    explicit CycleChart(const simon::EnergyAnalysisSummary &summary) : values(summary.cycles)
    {
        setMinimumHeight(116);
        setMaximumHeight(200);
    }

    void paintEvent(QPaintEvent *) override
    {
        if (values.empty()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor blue("#2563eb"), amber("#c05c13"), muted("#53667c");
        const QRectF plot(86, 32, width() - 104, height() - 57);
        p.setPen(muted);
        p.drawText(0, 16, tr("Energy (eV)"));
        p.setBrush(blue);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(110, 6, 11, 11, 2, 2);
        p.setPen(muted);
        p.drawText(128, 16, tr("Bath"));
        p.setPen(QPen(amber, 2));
        p.drawLine(198, 12, 216, 12);
        p.setPen(muted);
        p.drawText(224, 16, tr("Residual"));
        double low = 0, high = 0;
        for (const auto &cycle : values) {
            low = std::min({low, cycle.bath_eV, cycle.error_eV});
            high = std::max({high, cycle.bath_eV, cycle.error_eV});
        }
        if (high == low) high = 1;
        const auto y = [&](double v) { return plot.bottom() - (v - low) * plot.height() / (high - low); };
        for (int tick = 0; tick <= 2; ++tick) {
            const double value = low + (high - low) * tick * 0.5;
            p.setPen(QColor("#dce4ee"));
            p.drawLine(QPointF(plot.left(), y(value)), QPointF(plot.right(), y(value)));
            p.setPen(muted);
            p.drawText(QRectF(0, y(value) - 10, 76, 20), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(value, 'g', 3));
        }
        const double step = plot.width() / values.size();
        const double bar = std::min(step * .53, 54.);
        const int stride = std::max(1, int(std::ceil(40 / step)));
        QPolygonF residual;
        for (int i = 0; i < int(values.size()); ++i) {
            const auto &cycle = values[i];
            const double x = plot.left() + (i + .5) * step;
            const double top = y(cycle.bath_eV);
            p.fillRect(QRectF(x - bar / 2, std::min(top, y(0)), bar, std::abs(top - y(0))), blue);
            residual << QPointF(x, y(cycle.error_eV));
            if (i % stride == 0)
                p.drawText(QRectF(x - 20, plot.bottom() + 4, 40, 20), Qt::AlignCenter,
                           QString::number(cycle.cycle_index));
        }
        p.drawText(QRectF(0, plot.bottom() + 4, 76, 20), Qt::AlignRight | Qt::AlignVCenter, tr("Cycle"));
        p.setPen(QPen(amber, 2));
        p.drawPolyline(residual);
        p.setBrush(amber);
        if (step >= 10) for (const auto &point : residual) p.drawEllipse(point, 2.5, 2.5);
    }
};

class Heatmap final : public QGraphicsView {
    bool fitted = true;
public:
    explicit Heatmap(const QPixmap &image)
    {
        setScene(new QGraphicsScene(this));
        scene()->addPixmap(image)->setTransformationMode(Qt::SmoothTransformation);
        setBackgroundBrush(Qt::white);
        setFrameShape(QFrame::NoFrame);
        setDragMode(ScrollHandDrag);
    }
    void fit(bool on) {
        fitted = on;
        if (on) fitInView(scene()->itemsBoundingRect(), Qt::KeepAspectRatio);
        else resetTransform();
    }
    void resizeEvent(QResizeEvent *event) override {
        QGraphicsView::resizeEvent(event);
        if (fitted) fit(true);
    }
};

void showReport(QWidget *parent, const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(parent, QObject::tr("Energy report"), file.errorString());
        return;
    }
    auto *window = new QDialog(parent);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(QFileInfo(path).fileName());
    auto *layout = new QVBoxLayout(window);
    auto *text = new QPlainTextEdit(window);
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setPlainText(QString::fromUtf8(file.readAll()));
    layout->addWidget(text);
    window->resize(760, 510);
    window->show();
}
}

EnergyResultsDialog::EnergyResultsDialog(const EnergyReport &report, QWidget *parent)
    : QDialog(parent)
{
    setObjectName("energyResults");
    setWindowTitle(tr("Energy Analysis · %1").arg(QFileInfo(report.sourceFile).fileName()));
    setStyleSheet(QStringLiteral(
        "QDialog#energyResults { background: #f5f8fc; }"
        "QLabel { background: transparent; color: #52647a; }"
        "QLabel#title { color: #142b49; font-size: 19px; font-weight: 600; }"
        "QWidget#metrics { background: white; border: 1px solid #dbe3ed; border-radius: 8px; }"
        "QLabel[metric=true] { color: #17498f; font-size: 17px; font-weight: 600; }"));
    const auto &info = report.info;
    const auto &energy = report.summary;
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 14, 18, 14);
    layout->setSpacing(9);
    const auto mode = info.mode == EnergySettings::Mode::Fast ? tr("Fast preview") :
                      info.mode == EnergySettings::Mode::Accurate ? tr("Accurate") : tr("Balanced");
    auto *heading = new QHBoxLayout;
    auto *title = new QLabel(tr("Energy analysis"));
    title->setObjectName("title");
    heading->addWidget(title);
    heading->addStretch();
    heading->addWidget(new QLabel(tr("%1  ·  %2 cells  ·  %3 ps period  ·  %4 fs step  ·  %5 cycles recorded")
        .arg(mode).arg(info.cellCount).arg(number(info.clockPeriod * 1e12))
        .arg(number(info.timeStep * 1e15)).arg(energy.cycle_count)));
    layout->addLayout(heading);

    auto *card = new QWidget(this);
    card->setObjectName("metrics");
    auto *grid = new QGridLayout(card);
    grid->setContentsMargins(14, 10, 14, 10);
    const auto metric = [&](int col, const QString &caption, double value, const QString &unit) {
        auto *label = new QLabel(number(value) + " " + unit);
        label->setProperty("metric", true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setToolTip(QString::number(value, 'g', 15) + " " + unit);
        grid->addWidget(new QLabel(caption), 0, col);
        grid->addWidget(label, 1, col);
        grid->setColumnStretch(col, 1);
        return label;
    };
    metric(0, tr("Total bath energy"), energy.total_bath_eV, "eV");
    metric(1, tr("Bath per cycle"), energy.average_bath_eV, "eV");
    const double power = energy.average_bath_eV * simon::constants::QCHARGE * 1e9 / info.clockPeriod;
    auto *estimate = metric(2, tr("Est. mean bath power"), power, "nW");
    estimate->setObjectName("estimatedBathPower");
    estimate->setToolTip(tr("Mean bath energy per cycle in joules divided by the clock period in seconds."));
    metric(3, tr("Total residual"), energy.total_error_eV, "eV")->setStyleSheet("color:#a64b0c;");
    layout->addWidget(card);

    auto *tabs = new QTabWidget;
    auto *cycles = new QWidget;
    auto *body = new QVBoxLayout(cycles);
    body->addWidget(new CycleChart(energy), 2);
    auto *table = new QTableWidget(int(energy.cycles.size()), 5);
    table->setObjectName("energyCyclesTable");
    table->setHorizontalHeaderLabels({tr("Cycle"), tr("Bath (eV)"), tr("Clock (eV)"), tr("I/O (eV)"), tr("Residual (eV)")});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    for (int row = 0; row < int(energy.cycles.size()); ++row) {
        const auto &c = energy.cycles[row];
        int col = 0;
        for (const double value : {double(c.cycle_index), c.bath_eV, c.clock_eV, c.io_eV, c.error_eV}) {
            auto *item = new QTableWidgetItem(number(value));
            item->setTextAlignment(Qt::AlignCenter);
            item->setToolTip(QString::number(value, 'g', 15));
            table->setItem(row, col++, item);
        }
    }
    body->addWidget(table, 3);
    tabs->addTab(cycles, tr("Per cycle"));
    tabs->setObjectName("energyResultTabs");
    const QPixmap image = report.distributionImage.isEmpty() ? QPixmap() : QPixmap(report.distributionImage);
    if (!image.isNull()) {
        auto *page = new QWidget;
        auto *content = new QVBoxLayout(page);
        auto *map = new Heatmap(image);
        auto *toolbar = new QHBoxLayout;
        toolbar->addWidget(new QLabel(tr("Absolute bath energy per cell across recorded cycles")));
        toolbar->addStretch();
        auto *zoom = new QPushButton(tr("Actual size"));
        zoom->setCheckable(true);
        connect(zoom, &QPushButton::toggled, map, [map](bool checked) { map->fit(!checked); });
        toolbar->addWidget(zoom);
        content->addLayout(toolbar);
        content->addWidget(map);
        tabs->addTab(page, tr("Heatmap"));
    }
    layout->addWidget(tabs, 1);
    const auto balance = energy.total_bath_eV == 0
        ? tr("Bath energy is zero. The residual is the sum of bath, clock and I/O energies.")
        : tr("Residual magnitude is %1% of the bath total.")
              .arg(QString::number(100 * std::abs(energy.total_error_eV / energy.total_bath_eV), 'g', 3));
    auto *note = new QLabel(balance + tr(" Check startup effects and convergence before using the power estimate."));
    note->setToolTip(tr("Residual = bath + clock + I/O. Compare results across time steps and run lengths."));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto *buttons = new QHBoxLayout;
    auto *open = new QPushButton(tr("Open report"));
    open->setObjectName("openEnergyReport");
    open->setToolTip(report.reportFile);
    open->setEnabled(QFileInfo(report.reportFile).isFile());
    connect(open, &QPushButton::clicked, this, [this, path=report.reportFile] { showReport(this, path); });
    buttons->addWidget(open);
    auto *wave = new QPushButton(tr("Open waveform"));
    wave->setObjectName("openEnergyWaveform");
    wave->setToolTip(report.waveformFile);
    wave->setEnabled(QFileInfo(report.waveformFile).isFile());
    connect(wave, &QPushButton::clicked, this, [this, path=report.waveformFile] { emit waveformRequested(path); });
    buttons->addWidget(wave);
    buttons->addStretch();
    auto *close = new QPushButton(tr("Close"));
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    resize(QSize(900, 680).boundedTo(QApplication::primaryScreen()->availableGeometry().size() - QSize(32, 60)));
}
