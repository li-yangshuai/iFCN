#include "EnergyResultsDialog.h"
#include "waveformwindow.h"
#include "power/EnergyRun.h"
#include "ui/UiScale.h"
#include <QFileInfo>
#include <QFile>
#include <QFileDialog>
#include <QPdfWriter>
#include <QSaveFile>
#include <QShortcut>
#include <QSvgGenerator>
#include <algorithm>
#include <cmath>
#include <utility>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolButton>
#include <QToolTip>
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
    int columns = 0;
    void refresh(bool force) {
        const int next = UiScale::workspacePercent(window->size());
        const int panels = window->width() >= UiScale::px(935, next) ? 3 :
                           window->width() >= UiScale::px(780, next) ? 2 : 1;
        if (!force && scale == next && columns == panels) return;
        scale = next;
        columns = panels;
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

// Reserve the measured width of each numeric column. Only the table
// scrolls horizontally when the full precision cannot fit.
class CycleTable final : public QTableWidget {
    QVector<int> minimum;
public:
    using QTableWidget::QTableWidget;
    void measureColumns(int scale) {
        const auto metrics = fontMetrics();
        QFont bold = horizontalHeader()->font();
        bold.setBold(true);
        const QFontMetrics header(bold);
        minimum.resize(columnCount());
        for (int col = 0; col < columnCount(); ++col) {
            int widest = header.horizontalAdvance(horizontalHeaderItem(col)->text()) + UiScale::px(16, scale);
            for (int row = 0; row < rowCount(); ++row)
                widest = qMax(widest, metrics.horizontalAdvance(item(row, col)->text()) + UiScale::px(12, scale));
            minimum[col] = widest;
        }
        fitColumns();
    }
private:
    void fitColumns() {
        if (minimum.isEmpty()) return;
        int extra = viewport()->width();
        for (int w : minimum) extra -= w;
        for (int col = 0; col < columnCount(); ++col) {
            const int pad = col ? qMax(0, extra) / (columnCount() - col) : 0;
            setColumnWidth(col, minimum[col] + pad);
            extra -= pad;
        }
    }
    void resizeEvent(QResizeEvent *event) override {
        QTableWidget::resizeEvent(event);
        fitColumns();
    }
};

class CycleChart final : public QWidget {
    std::vector<simon::EnergyCycleDissipation> values;
    QToolButton *residualButton;
    int scale = 100;
    int px(int value) const { return UiScale::px(value, scale); }
public:
    explicit CycleChart(const simon::EnergyAnalysisSummary &summary) : values(summary.cycles) {
        setMouseTracking(true);
        setObjectName("energyCycleChart");
        auto *header = new QHBoxLayout(this);
        header->setContentsMargins(0, 0, 0, 0);
        header->setAlignment(Qt::AlignTop);
        header->addWidget(new QLabel(tr("Energy (eV)")));
        header->addStretch();
        const auto seriesButton = [this, header](const QString &name, const QString &caption) {
            auto *button = new QToolButton(this);
            button->setObjectName(name);
            button->setText(caption);
            button->setToolButtonStyle(Qt::ToolButtonTextOnly);
            button->setCheckable(true);
            button->setAutoExclusive(true);
            header->addWidget(button);
            return button;
        };
        auto *bathButton = seriesButton("energyBathView", tr("Bath energy"));
        residualButton = seriesButton("energyResidualView", tr("Residual"));
        bathButton->setChecked(true);
        connect(residualButton, &QToolButton::toggled, this, [this] { update(); });
    }
    QString exportSuffix() const {
        return residualButton->isChecked() ? QStringLiteral("_residual") : QStringLiteral("_bath_energy");
    }
    void link(CycleTable *cycles) {
        table = cycles;
        connect(table, &QTableWidget::currentCellChanged, this, [this] { update(); });
    }
private:
    CycleTable *table = nullptr;
    QRectF hitArea;
    int cycleAt(QPoint pos) const {
        if (!hitArea.contains(pos) || values.empty()) return -1;
        return qMin(int(values.size()) - 1, int((pos.x() - hitArea.left()) * values.size() / hitArea.width()));
    }
    void mousePressEvent(QMouseEvent *event) override {
        const int row = cycleAt(event->pos());
        if (event->button() == Qt::LeftButton && row >= 0) {
            table->setCurrentCell(row, 0);
            table->scrollToItem(table->item(row, 0));
            table->setFocus();
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        const int row = cycleAt(event->pos());
        setCursor(row < 0 ? Qt::ArrowCursor : Qt::PointingHandCursor);
        if (row < 0) return QToolTip::hideText();
        QStringList lines;
        for (int col = 0; col < table->columnCount(); ++col)
            lines << table->horizontalHeaderItem(col)->text() + "  " + table->item(row, col)->text();
        QToolTip::showText(event->globalPos(), lines.join('\n'), this);
    }
public:
    void setScale(int percent)
    {
        scale = percent;
        layout()->setSpacing(px(4));
        setMinimumSize(px(310), px(102));
        update();
    }

    void paintEvent(QPaintEvent *) override
    {
        if (values.empty()) return;
        QPainter p(this);
        hitArea = draw(p, size(), false);
    }

    // Render from this run's data, independent of window size, selection and theme.
    QRectF draw(QPainter &p, QSize size, bool exporting) const
    {
        const auto px = [this, exporting](int n) { return exporting ? n : this->px(n); };
        const auto ink = [exporting](QColor light) { return exporting ? light : UiScale::color(light); };
        p.setRenderHint(QPainter::Antialiasing);
        const bool residual = residualButton->isChecked();
        const auto color = ink(residual ? QColor("#c05c13") : QColor("#2563eb"));
        const auto muted = ink(QColor("#53667c"));
        const auto grid = ink(QColor("#dce4ee"));
        const auto metrics = p.fontMetrics();
        const int labelWidth = qMax(px(76), metrics.horizontalAdvance("-9.99e-123"));
        const int line = qMax(px(20), metrics.height());
        const int left = labelWidth + px(10);
        const int header = exporting ? line : layout()->sizeHint().height();
        const QRectF plot(left, header + px(12), size.width() - left - px(18),
                          size.height() - header - line - px(17));
        if (values.empty() || plot.isEmpty()) return {};
        if (exporting) {
            p.setPen(muted);
            p.drawText(0, metrics.ascent(), residual ? tr("Residual (eV)") : tr("Bath (eV)"));
        }
        double low = 0, high = 0;
        for (const auto &cycle : values) {
            const double value = residual ? cycle.error_eV : cycle.bath_eV;
            low = std::min(low, value);
            high = std::max(high, value);
        }
        if (high == low) high = 1;
        const auto y = [&](double v) { return plot.bottom() - (v - low) * plot.height() / (high - low); };
        const int ticks = qBound(2, int(plot.height() / (1.5 * line)), 5);
        for (int tick = 0; tick <= ticks; ++tick) {
            const double value = low + (high - low) * tick / ticks;
            p.setPen(grid);
            p.drawLine(QPointF(plot.left(), y(value)), QPointF(plot.right(), y(value)));
            p.setPen(muted);
            p.drawText(QRectF(0, y(value) - line / 2, labelWidth, line), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(value, 'g', 3));
        }
        const double step = plot.width() / values.size();
        p.setPen(QPen(muted, 1));
        p.drawLine(QPointF(plot.left(), y(0)), QPointF(plot.right(), y(0)));
        const int selected = exporting ? -1 : table->currentRow();
        if (selected >= 0) {
            QColor shade = color;
            shade.setAlpha(42);
            p.fillRect(QRectF(plot.left() + step * selected, plot.top(), step, plot.height()), shade);
        }
        const double bar = std::min(step * .53, double(px(54)));
        const int tickWidth = qMax(px(40), metrics.horizontalAdvance(
            QString::number(values.back().cycle_index)) + px(10));
        const int stride = std::max(1, int(std::ceil(tickWidth / step)));
        QPolygonF points;
        for (int i = 0; i < int(values.size()); ++i) {
            const auto &cycle = values[i];
            const double x = plot.left() + (i + .5) * step;
            if (residual) {
                points << QPointF(x, y(cycle.error_eV));
            } else {
                const double top = y(cycle.bath_eV);
                p.fillRect(QRectF(x - bar / 2, std::min(top, y(0)), bar, std::abs(top - y(0))), color);
            }
            p.setPen(i == selected ? color : muted);
            if (i % stride == 0)
                p.drawText(QRectF(qMin(x - tickWidth / 2., size.width() - double(tickWidth)),
                                  plot.bottom() + px(4), tickWidth, line), Qt::AlignCenter,
                           QString::number(cycle.cycle_index));
        }
        p.setPen(muted);
        p.drawText(QRectF(0, plot.bottom() + px(4), labelWidth, line), Qt::AlignRight | Qt::AlignVCenter, tr("Cycle"));
        if (residual) {
            p.setPen(QPen(color, px(2)));
            p.drawPolyline(points);
            p.setBrush(color);
            const double radius = px(5) / 2.;
            if (step >= px(10)) for (const auto &point : points) p.drawEllipse(point, radius, radius);
        }
        return plot;
    }
};

bool savePlot(const QString &path, const CycleChart *chart, const QPixmap &heatmap)
{
    const auto format = QFileInfo(path).suffix().toLower();
    const QSize size = chart ? QSize(1080, 540) : heatmap.size();
    QSaveFile out(path);
    if (size.isEmpty() || !out.open(QIODevice::WriteOnly)) return false;
    const auto render = [&](QPaintDevice &device) {
        QPainter painter(&device);
        if (!painter.isActive()) return false;
        painter.setWindow(QRect(QPoint(), size));
        if (chart) {
            painter.fillRect(QRect(QPoint(), size), Qt::white);
            QFont font = chart->font();
            font.setPixelSize(17);
            painter.setFont(font);
            painter.translate(24, 24);
            chart->draw(painter, size - QSize(48, 48), true);
        } else {
            painter.drawPixmap(QRect(QPoint(), size), heatmap);
        }
        return painter.end();
    };
    if (format == "png") {
        if (chart) {
            QImage image(size * 2, QImage::Format_RGB32);
            if (image.isNull() || !render(image) || !image.save(&out, "PNG")) return false;
        } else if (!heatmap.save(&out, "PNG")) return false;
    } else if (format == "pdf") {
        QPdfWriter pdf(&out);
        pdf.setPageSize(QPageSize(size, QString(), QPageSize::ExactMatch));
        pdf.setPageMargins(QMarginsF());
        if (!render(pdf)) return false;
    } else if (format == "svg") {
        QSvgGenerator svg;
        svg.setOutputDevice(&out);
        svg.setViewBox(QRect(QPoint(), size));
        svg.setSize(size);
        if (!render(svg)) return false;
    } else return false;
    return out.commit();
}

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
        text->setFont(UiScale::codeFont(10, scale));
        text->setStyleSheet(UiScale::style("QPlainTextEdit { font-size: @uiFont; }", scale));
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
    const QString detailsText = tr("%1  ·  %2 cells  ·  %3 ps period  ·  %4 fs step  ·  %5 cycles recorded")
        .arg(mode).arg(info.cellCount).arg(number(info.clockPeriod * 1e12))
        .arg(number(info.timeStep * 1e15)).arg(energy.cycle_count);
    const auto shortText = tr("%1 · %2 cells · %3 cycles").arg(mode).arg(info.cellCount).arg(energy.cycle_count);
    auto *details = new QLabel;
    details->setToolTip(detailsText);
    details->setWordWrap(true);
    details->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    heading->addWidget(details, 1);
    layout->addLayout(heading);

    auto *settings = new QWidget(contents);
    settings->setObjectName("energyRunSettings");
    auto *values = new QGridLayout(settings);
    const auto parameter = [values](const QString &name, const QString &value) {
        const int column = values->count() / 2;
        values->addWidget(new QLabel(name), 0, column);
        auto *label = new QLabel(value);
        label->setProperty("metric", true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        values->addWidget(label, 1, column);
    };
    parameter(tr("Solver mode"), mode);
    parameter(tr("Cell count"), locale().toString(qulonglong(info.cellCount)));
    parameter(tr("Clock period"), tr("%1 ps").arg(number(info.clockPeriod * 1e12)));
    parameter(tr("Time step"), tr("%1 fs").arg(number(info.timeStep * 1e15)));
    parameter(tr("Time window"), tr("%1 ps").arg(number(info.duration * 1e12)));
    parameter(tr("Samples"), locale().toString(qulonglong(info.sampleCount)));
    parameter(tr("Recorded cycles"), QString::number(energy.cycle_count));
    layout->addWidget(settings);

    auto *card = new QWidget(contents);
    card->setObjectName("metrics");
    auto *grid = new QGridLayout(card);
    QList<QWidget *> metrics;
    const auto metric = [&](int col, const QString &caption, double value, const QString &unit) {
        auto *label = new QLabel(number(value) + " " + unit);
        label->setProperty("metric", true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setToolTip(QString::number(value, 'g', 15) + " " + unit);
        auto *name = new QLabel(caption);
        name->setWordWrap(true);
        auto *pair = new QWidget(card);
        auto *group = new QVBoxLayout(pair);
        group->setContentsMargins(0, 0, 0, 0);
        group->setSpacing(2);
        group->addWidget(name);
        group->addWidget(label);
        metrics.insert(col, pair);
        return label;
    };
    metric(0, tr("Total bath energy"), energy.total_bath_eV, "eV");
    metric(1, tr("Bath per cycle"), energy.average_bath_eV, "eV");
    const double power = energy.average_bath_eV * simon::constants::QCHARGE * 1e9 / info.clockPeriod;
    auto *estimate = metric(2, tr("Est. mean bath power"), power, "nW");
    estimate->setObjectName("estimatedBathPower");
    estimate->setToolTip(tr("Mean bath energy per cycle in joules divided by the clock period in seconds."));
    metric(3, tr("Total residual"), energy.total_error_eV, "eV")->setObjectName("totalResidual");

    auto *tabs = new QTabWidget;
    tabs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    auto *cycles = new QWidget;
    auto *body = new QVBoxLayout(cycles);
    auto *chart = new CycleChart(energy);
    auto *splitter = new QSplitter(Qt::Vertical);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(chart);
    auto *table = new CycleTable(int(energy.cycles.size()), 5);
    chart->link(table);
    table->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    table->setObjectName("energyCyclesTable");
    table->setHorizontalHeaderLabels({tr("Cycle"), tr("Bath (eV)"), tr("Clock (eV)"), tr("I/O (eV)"), tr("Residual (eV)")});
    table->verticalHeader()->hide();
    table->setWordWrap(false);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setMinimumSectionSize(0);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setShowGrid(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    for (int row = 0; row < int(energy.cycles.size()); ++row) {
        const auto &c = energy.cycles[row];
        int col = 0;
        for (const double value : {double(c.cycle_index), c.bath_eV, c.clock_eV, c.io_eV, c.error_eV}) {
            auto *item = new QTableWidgetItem(col == 0 ? QString::number(c.cycle_index) : number(value));
            item->setTextAlignment(Qt::AlignCenter);
            item->setToolTip(QString::number(value, 'g', 15));
            table->setItem(row, col++, item);
        }
    }
    splitter->addWidget(table);
    body->addWidget(splitter);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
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
        zoom->setToolTip(tr("Switch between original size and fit to window. Drag the heatmap to pan."));
        zoom->setCheckable(true);
        connect(zoom, &QPushButton::toggled, map, [map](bool checked) { map->fit(!checked); });
        toolbar->addWidget(zoom);
        content->addLayout(toolbar);
        content->addWidget(map);
        tabs->addTab(page, tr("Heatmap"));
    }
    auto *save = new QPushButton(tr("Save Chart…"), tabs);
    save->setObjectName("saveEnergyPlot");
    save->setToolTip(tr("Save the current plot as PNG, PDF or SVG (%1).")
                     .arg(QKeySequence(QKeySequence::Save).toString(QKeySequence::NativeText)));
    save->setAutoDefault(false);
    auto *saveShortcut = new QShortcut(QKeySequence::Save, this);
    connect(saveShortcut, &QShortcut::activated, save, &QPushButton::click);
    tabs->setCornerWidget(save);
    connect(tabs, &QTabWidget::currentChanged, save, [save](int index) {
        save->setText(index == 0 ? tr("Save Chart…") : tr("Save Heatmap…"));
    });
    // Keep the original pixels: later runs may overwrite the distribution PNG.
    const QFileInfo file(report.reportFile);
    const auto base = file.absoluteDir().filePath(file.completeBaseName());
    connect(save, &QPushButton::clicked, this, [this, chart, image, tabs, save, base] {
        const bool cycles = tabs->currentIndex() == 0;
        QFileDialog dialog(this, save->text(), base + (cycles ? chart->exportSuffix() : QStringLiteral("_heatmap")));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setNameFilters({tr("PNG image (*.png)"), tr("PDF document (*.pdf)"), tr("SVG image (*.svg)")});
        dialog.setDefaultSuffix("png");
        connect(&dialog, &QFileDialog::filterSelected, &dialog, [&dialog](const QString &filter) {
            dialog.setDefaultSuffix(filter.section("*.", 1).section(')', 0, 0));
        });
        if (dialog.exec() != QDialog::Accepted) return;
        const auto path = dialog.selectedFiles().value(0);
        if (!savePlot(path, cycles ? chart : nullptr, image))
            QMessageBox::warning(this, tr("Save Failed"), tr("Could not save the image to %1.").arg(path));
    });
    layout->addWidget(card);
    layout->addWidget(tabs, 1);
    const auto balance = energy.total_bath_eV == 0
        ? tr("Bath energy is zero. The residual is the sum of bath, clock and I/O energies.")
        : tr("Residual magnitude is %1% of the bath total.")
              .arg(QString::number(100 * std::abs(energy.total_error_eV / energy.total_bath_eV), 'g', 3));
    const auto caution = tr(" Check startup effects and convergence before using the power estimate.");
    auto *note = new QLabel;
    note->setToolTip(tr("Residual = bath + clock + I/O. Compare results across time steps and run lengths.") + caution);
    note->setWordWrap(true);
    layout->addWidget(note);
    scroll->setWidget(contents);
    auto *pages = new QStackedWidget;
    pages->addWidget(scroll);
    outer->addWidget(pages, 1);
    auto *buttons = new QHBoxLayout;
    // Published file names are reused by the next run. Each history entry
    // must keep its own attachments, just like the chart and heatmap.
    const auto snapshot = [this](const QString &file) {
        if (!snapshots.isValid() || file.isEmpty()) return QString();
        const auto path = snapshots.filePath(QFileInfo(file).fileName());
        return QFile::copy(file, path) ? path : QString();
    };
    const auto reportPath = snapshot(report.reportFile);
    const auto waveformPath = snapshot(report.waveformFile);
    auto *open = new QPushButton(tr("Open report"));
    open->setObjectName("openEnergyReport");
    open->setToolTip(reportPath.isEmpty() ? tr("The report for this run is unavailable.")
        : tr("View per-cycle and per-cell energy values for this run."));
    open->setEnabled(!reportPath.isEmpty());
    connect(open, &QPushButton::clicked, this, [this, reportPath] { showReport(this, reportPath); });
    buttons->addWidget(open);
    auto *wave = new QPushButton(tr("Open waveform"));
    wave->setObjectName("openEnergyWaveform");
    const auto waveTip = waveformPath.isEmpty() ? tr("The waveform for this run is unavailable.")
        : tr("Inspect the signals recorded during this energy analysis.");
    wave->setToolTip(waveTip);
    wave->setEnabled(!waveformPath.isEmpty());
    wave->setAutoDefault(false);
    // A history entry owns one waveform view. Switching pages keeps the
    // selected cycle, waveform cursors and zoom intact without stacking windows.
    connect(wave, &QPushButton::clicked, this,
            [pages, wave, waveTip, waveformPath, output = report.waveformFile, saveShortcut] {
        const bool showWave = pages->currentIndex() == 0;
        if (showWave && pages->count() == 1) {
            auto *viewer = new WaveformWindow(pages, waveformPath, Qt::Widget);
            viewer->setWindowFilePath(output);
            viewer->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
            pages->addWidget(viewer);
        }
        saveShortcut->setEnabled(!showWave);
        pages->setCurrentIndex(showWave ? 1 : 0);
        wave->setText(showWave ? tr("Back to energy") : tr("Open waveform"));
        wave->setToolTip(showWave ? tr("Back to energy") : waveTip);
    });
    buttons->addWidget(wave);
    buttons->addStretch();
    auto *close = new QPushButton(tr("Close"));
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(close);
    outer->addLayout(buttons);
    resize(UiScale::windowSize(this, {1120, 670}));
    new WindowScale(this, [=](int scale) {
        const auto px = [scale](int value) { return UiScale::px(value, scale); };
        const bool wide = width() >= px(935);
        const bool compact = width() < px(780);
        settings->setVisible(wide);
        title->setVisible(!wide);
        details->setVisible(!wide);
        details->setText(compact ? shortText : detailsText);
        note->setText(compact ? balance : balance + caution);
        const int columns = compact ? 2 : 4;
        const auto orientation = wide ? Qt::Horizontal : Qt::Vertical;
        if (splitter->orientation() != orientation || !splitter->property("sized").toBool()) {
            splitter->setOrientation(orientation);
            splitter->setSizes(wide ? QList<int>{430, 570} : QList<int>{480, 520});
            splitter->setProperty("sized", true);
        }
        for (int i = 0; i < metrics.size(); ++i) {
            grid->addWidget(metrics.at(i), i / columns, i % columns);
            grid->setColumnStretch(i, i < columns ? 1 : 0);
        }
        setFont(UiScale::uiFont(scale));
        setStyleSheet(UiScale::style(QStringLiteral(
            "QLabel, QTableWidget, QHeaderView, QTabBar, QToolButton, QPushButton { font-size: @uiFont; }"
            "QWidget#energyCycleChart { font-size: 14px; }"
            "QWidget#energyCycleChart QToolButton { min-height: 16px; padding: 2px 6px; border: 1px solid #dbe3ed; }"
            "QWidget#energyCycleChart QToolButton:hover { border-color: @accent; }"
            "QWidget#energyCycleChart QToolButton:checked { background: @primary; color: white; border-color: @primary; }"
            "QLabel#analysisCaption { font-weight: 500; color: #253242; }"
            "QSplitter::handle { background: #e2e7ed; }"
            "QSplitter::handle:hover { background: @accent; }"
            "QDialog#energyResults, QWidget#energyContents { background: #f5f8fc; }"
            "QLabel { background: transparent; color: #52647a; }"
            "QLabel#title { color: #142b49; font-size: 15px; font-weight: 500; }"
            "QWidget#metrics, QWidget#energyRunSettings { background: #ffffff; border: 1px solid #dbe3ed; }"
            "QWidget#metrics QWidget { background: transparent; }"
            "QLabel#analysisWarning { color: #a64b0c; font-weight: 500; }"
            "QWidget#analysisRun QToolButton { min-height: 16px; padding: 2px 6px; color: #144d81; font-weight: 500; }"
            "QLabel[metric=true] { color: #253242; font-weight: 500; }"
            "QWidget#metrics QLabel[metric=true] { color: #17498f; font-size: 15px; font-weight: 500; }"
            "QWidget#metrics QLabel#totalResidual { color: #a64b0c; }"
            "QPushButton#openEnergyReport:enabled { background: @primary; color: white; border-color: @primary; }"
            "QPushButton#openEnergyReport:enabled:hover { background: @primaryHover; }"
            "QHeaderView::section { padding: 2px 4px; }"
            "QPushButton#saveEnergyPlot { min-height: 16px; padding: 2px 8px; color: #144d81; }"
            "QTabBar::tab { padding: 3px 8px; }"
            "QPushButton { min-height: 18px; padding: 3px 9px; }"), scale));
        const int margin = px(compact ? 5 : 8);
        outer->setContentsMargins(px(9), margin, px(9), margin);
        outer->setSpacing(px(compact ? 4 : 6));
        layout->setSpacing(px(compact ? 3 : 5));
        values->setContentsMargins(px(9), px(5), px(9), px(5));
        values->setVerticalSpacing(px(2));
        splitter->setHandleWidth(px(5));
        grid->setContentsMargins(px(8), px(compact ? 4 : 6), px(8), px(compact ? 4 : 6));
        grid->setHorizontalSpacing(px(7));
        grid->setVerticalSpacing(px(compact ? 3 : 5));
        body->setContentsMargins(px(5), px(4), px(5), px(4));
        chart->setScale(scale);
        table->setMinimumHeight(px(73));
        // Leave room for the second row of metrics on a short, narrow screen.
        tabs->setMinimumHeight(px(compact ? 216 : 224));
        table->setMinimumWidth(px(270));
        table->verticalHeader()->setMinimumSectionSize(px(20));
        table->verticalHeader()->setDefaultSectionSize(px(24));
        table->measureColumns(scale);
    });
}
