#include "EnergyResultsDialog.h"
#include "power/EnergyRun.h"
#include "ui/UiScale.h"
#include <QFileInfo>
#include <QFile>
#include <algorithm>
#include <cmath>
#include <utility>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
QString number(double value) { return QString::number(value, 'g', 6); }

// Results and reports stay open while the user resizes them or changes zoom.
class WindowScale final : public QObject {
    QWidget *window;
    std::function<void(int)> apply;
    int scale = 0;
    void refresh(bool force) {
        const int next = UiScale::workspacePercent(window->width());
        if (!force && scale == next) return;
        scale = next;
        apply(scale);
    }
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Resize) refresh(false);
        return false;
    }
public:
    WindowScale(QWidget *host, std::function<void(int)> update)
        : QObject(host), window(host), apply(std::move(update))
    {
        window->installEventFilter(this);
        UiScale::onChanged(this, [this] { refresh(true); });
    }
};

class CycleChart final : public QWidget {
    std::vector<simon::EnergyCycleDissipation> values;
    int scale = 100;
    int px(int value) const { return UiScale::px(value, scale); }
public:
    explicit CycleChart(const simon::EnergyAnalysisSummary &summary) : values(summary.cycles) {}
    void setScale(int percent)
    {
        scale = percent;
        setMinimumSize(px(310), px(108));
        setMaximumHeight(px(200));
        update();
    }

    void paintEvent(QPaintEvent *) override
    {
        if (values.empty()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto blue = UiScale::color(QColor("#2563eb"));
        const auto amber = UiScale::color(QColor("#c05c13"));
        const auto muted = UiScale::color(QColor("#53667c"));
        const auto grid = UiScale::color(QColor("#dce4ee"));
        const auto metrics = p.fontMetrics();
        const int labelWidth = qMax(px(76), metrics.horizontalAdvance("-9.99e-123"));
        const int line = qMax(px(20), metrics.height());
        const int left = labelWidth + px(10);
        const QRectF plot(left, line + px(12), width() - left - px(18), height() - 2 * line - px(17));
        const int baseline = metrics.ascent();
        int x = 0;
        const auto legend = [&](const QString &text) {
            p.setPen(muted);
            p.drawText(x, baseline, text);
            x += metrics.horizontalAdvance(text) + px(30);
        };
        legend(tr("Energy (eV)"));
        p.setBrush(blue);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(x, baseline - px(10), px(11), px(11), px(2), px(2));
        x += px(18);
        legend(tr("Bath"));
        p.setPen(QPen(amber, px(2)));
        p.drawLine(x, baseline - px(4), x + px(18), baseline - px(4));
        x += px(26);
        legend(tr("Residual"));
        double low = 0, high = 0;
        for (const auto &cycle : values) {
            low = std::min({low, cycle.bath_eV, cycle.error_eV});
            high = std::max({high, cycle.bath_eV, cycle.error_eV});
        }
        if (high == low) high = 1;
        const auto y = [&](double v) { return plot.bottom() - (v - low) * plot.height() / (high - low); };
        for (int tick = 0; tick <= 2; ++tick) {
            const double value = low + (high - low) * tick * 0.5;
            p.setPen(grid);
            p.drawLine(QPointF(plot.left(), y(value)), QPointF(plot.right(), y(value)));
            p.setPen(muted);
            p.drawText(QRectF(0, y(value) - line / 2, labelWidth, line), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(value, 'g', 3));
        }
        const double step = plot.width() / values.size();
        const double bar = std::min(step * .53, double(px(54)));
        const int stride = std::max(1, int(std::ceil(px(40) / step)));
        QPolygonF residual;
        for (int i = 0; i < int(values.size()); ++i) {
            const auto &cycle = values[i];
            const double x = plot.left() + (i + .5) * step;
            const double top = y(cycle.bath_eV);
            p.fillRect(QRectF(x - bar / 2, std::min(top, y(0)), bar, std::abs(top - y(0))), blue);
            residual << QPointF(x, y(cycle.error_eV));
            if (i % stride == 0)
                p.drawText(QRectF(x - px(20), plot.bottom() + px(4), px(40), line), Qt::AlignCenter,
                           QString::number(cycle.cycle_index));
        }
        p.drawText(QRectF(0, plot.bottom() + px(4), labelWidth, line), Qt::AlignRight | Qt::AlignVCenter, tr("Cycle"));
        p.setPen(QPen(amber, px(2)));
        p.drawPolyline(residual);
        p.setBrush(amber);
        const double radius = px(5) / 2.;
        if (step >= px(10)) for (const auto &point : residual) p.drawEllipse(point, radius, radius);
    }
};

class Heatmap final : public QGraphicsView {
    bool fitted = true;
public:
    explicit Heatmap(const QPixmap &image)
    {
        setScene(new QGraphicsScene(this));
        scene()->addPixmap(image)->setTransformationMode(Qt::SmoothTransformation);
        UiScale::onChanged(this, [this] { setBackgroundBrush(UiScale::color(Qt::white)); });
        setFrameShape(QFrame::NoFrame);
        setDragMode(ScrollHandDrag);
        fit(true);
    }
    void fit(bool on) {
        fitted = on;
        setHorizontalScrollBarPolicy(on ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
        setVerticalScrollBarPolicy(on ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
        if (on) fitInView(sceneRect(), Qt::KeepAspectRatio);
        else resetTransform();
    }
    void resizeEvent(QResizeEvent *event) override {
        QGraphicsView::resizeEvent(event);
        if (fitted) fitInView(sceneRect(), Qt::KeepAspectRatio);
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
    UiScale::installZoomShortcuts(window);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(QFileInfo(path).fileName());
    auto *layout = new QVBoxLayout(window);
    auto *text = new QPlainTextEdit(window);
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setPlainText(QString::fromUtf8(file.readAll()));
    layout->addWidget(text);
    window->resize(UiScale::windowSize(window, {760, 510}));
    new WindowScale(window, [text](int scale) {
        text->setStyleSheet(UiScale::style("QPlainTextEdit { font-size: 15px; }", scale));
    });
    window->show();
}
}

EnergyResultsDialog::EnergyResultsDialog(const EnergyReport &report, QWidget *parent)
    : QDialog(parent)
{
    setObjectName("energyResults");
    UiScale::installZoomShortcuts(this);
    setWindowTitle(tr("Energy Analysis · %1").arg(QFileInfo(report.sourceFile).fileName()));
    const auto &info = report.info;
    const auto &energy = report.summary;
    auto *outer = new QVBoxLayout(this);
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *contents = new QWidget;
    contents->setObjectName("energyContents");
    auto *layout = new QVBoxLayout(contents);
    layout->setContentsMargins(0, 0, 0, 0);
    const auto mode = info.mode == EnergySettings::Mode::Fast ? tr("Fast preview") :
                      info.mode == EnergySettings::Mode::Accurate ? tr("Accurate") : tr("Balanced");
    auto *heading = new QHBoxLayout;
    auto *title = new QLabel(tr("Energy analysis"));
    title->setObjectName("title");
    heading->addWidget(title);
    auto *details = new QLabel(tr("%1  ·  %2 cells  ·  %3 ps period  ·  %4 fs step  ·  %5 cycles recorded")
        .arg(mode).arg(info.cellCount).arg(number(info.clockPeriod * 1e12))
        .arg(number(info.timeStep * 1e15)).arg(energy.cycle_count));
    details->setWordWrap(true);
    details->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    heading->addWidget(details, 1);
    layout->addLayout(heading);

    auto *card = new QWidget(contents);
    card->setObjectName("metrics");
    auto *grid = new QGridLayout(card);
    const auto metric = [&](int col, const QString &caption, double value, const QString &unit) {
        auto *label = new QLabel(number(value) + " " + unit);
        label->setProperty("metric", true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setToolTip(QString::number(value, 'g', 15) + " " + unit);
        auto *name = new QLabel(caption);
        name->setWordWrap(true);
        grid->addWidget(name, 0, col);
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
    metric(3, tr("Total residual"), energy.total_error_eV, "eV")->setObjectName("totalResidual");
    layout->addWidget(card);

    auto *tabs = new QTabWidget;
    auto *cycles = new QWidget;
    auto *body = new QVBoxLayout(cycles);
    auto *chart = new CycleChart(energy);
    body->addWidget(chart, 2);
    auto *table = new QTableWidget(int(energy.cycles.size()), 5);
    table->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    table->setObjectName("energyCyclesTable");
    table->setHorizontalHeaderLabels({tr("Cycle"), tr("Bath (eV)"), tr("Clock (eV)"), tr("I/O (eV)"), tr("Residual (eV)")});
    table->verticalHeader()->hide();
    table->setWordWrap(false);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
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
        map->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        auto *toolbar = new QHBoxLayout;
        auto *description = new QLabel(tr("Absolute bath energy per cell across recorded cycles"));
        description->setWordWrap(true);
        toolbar->addWidget(description, 1);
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
    scroll->setWidget(contents);
    outer->addWidget(scroll, 1);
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
    outer->addLayout(buttons);
    resize(UiScale::windowSize(this, {900, 680}));
    new WindowScale(this, [this, outer, layout, grid, table, chart, body](int scale) {
        const auto px = [scale](int value) { return UiScale::px(value, scale); };
        setStyleSheet(UiScale::style(QStringLiteral(
            "QWidget { font-size: 15px; }"
            "QDialog#energyResults, QWidget#energyContents { background: #f5f8fc; }"
            "QLabel { background: transparent; color: #52647a; }"
            "QLabel#title { color: #142b49; font-size: 19px; font-weight: 600; }"
            "QWidget#metrics { background: #ffffff; border: 1px solid #dbe3ed; border-radius: 8px; }"
            "QLabel[metric=true] { color: #17498f; font-size: 17px; font-weight: 600; }"
            "QLabel#totalResidual { color: #a64b0c; }"
            "QHeaderView::section { padding: 2px 4px; }"
            "QTabBar::tab { padding: 3px 8px; }"
            "QPushButton { min-height: 18px; padding: 3px 9px; }"), scale));
        outer->setContentsMargins(px(9), px(8), px(9), px(8));
        outer->setSpacing(px(6));
        layout->setSpacing(px(6));
        grid->setContentsMargins(px(8), px(6), px(8), px(6));
        grid->setHorizontalSpacing(px(7));
        grid->setVerticalSpacing(px(3));
        body->setContentsMargins(px(5), px(4), px(5), px(4));
        chart->setScale(scale);
        table->setMinimumHeight(px(90));
        table->verticalHeader()->setDefaultSectionSize(px(24));
        table->horizontalHeader()->setMinimumSectionSize(px(100));
    });
}
