#include "EnergySettingsDialog.h"
#include "ui/UiScale.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QScrollArea>
#include <QResizeEvent>
#include <QSpinBox>
#include <QVBoxLayout>

EnergySettingsDialog::EnergySettingsDialog(const QString &sourceFile, int cellCount,
                                           const EnergySettings &initial, QWidget *parent)
    : QDialog(parent)
{
    using Mode = EnergySettings::Mode;
    const auto preferred = UiScale::windowSize(this, {556, 520});
    const bool compact = preferred.height() < UiScale::px(450) || preferred.width() < UiScale::px(556);
    const int scale = UiScale::workspacePercent(parent ? parent->window()->size() : preferred);
    const auto px = [scale](int value) { return UiScale::px(value, scale); };
    setWindowTitle(tr("Energy Analysis"));
    setObjectName("energySettingsDialog");
    fitControls(scale);

    auto *outer = new QVBoxLayout(this);
    const int margin = qMin(15, px(compact ? 10 : 16));
    outer->setContentsMargins(margin, margin, margin, margin);
    outer->setSpacing(px(compact ? 8 : 16));
    auto *header = new QGridLayout;
    auto *heading = new QLabel(tr("Energy analysis"), this);
    heading->setObjectName("heading");
    header->addWidget(heading, 0, 0, 1, 2);
    auto *source = new QLabel(this);
    source->setTextFormat(Qt::PlainText);
    source->setText(source->fontMetrics().elidedText(QFileInfo(sourceFile).fileName(), Qt::ElideMiddle, px(350)));
    source->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    source->setToolTip(sourceFile);
    header->addWidget(source, 1, 0);
    header->setColumnStretch(0, 1);
    const auto cellLabel = cellCount == 1 ? tr("1 cell") : tr("%1 cells").arg(locale().toString(cellCount));
    header->addWidget(new QLabel(cellLabel, this), 1, 1, Qt::AlignRight);
    outer->addLayout(header);

    auto *panel = new QWidget(this);
    panel->setObjectName("settingsPanel");
    auto *body = new QVBoxLayout(panel);
    body->setContentsMargins(margin, margin, margin, margin);
    body->setSpacing(px(compact ? 8 : 14));
    auto *fields = new QGridLayout;
    fields->setHorizontalSpacing(px(9));
    const int columns = preferred.width() < px(500) ? 2 : 3;
    const auto field = [&](int index, const QString &title, QWidget *input) {
        const int row = 2 * (index / columns);
        const int column = index % columns;
        if (!title.isEmpty()) {
            auto *label = new QLabel(title, panel);
            label->setBuddy(input);
            fields->addWidget(label, row, column);
        }
        fields->addWidget(input, row + 1, column);
        fields->setColumnStretch(column, 1);
    };
    mode = new QComboBox(panel);
    mode->setObjectName("energyMode");
    mode->setToolTip(tr("Choose how finely to sample each clock cycle. Smaller time steps take longer."));
    mode->addItem(tr("Automatic"), int(Mode::Automatic));
    mode->addItem(tr("Accurate"), int(Mode::Accurate));
    mode->addItem(tr("Balanced"), int(Mode::Balanced));
    mode->addItem(tr("Fast"), int(Mode::Fast));
    field(0, tr("Solver mode"), mode);

    period = new QDoubleSpinBox(panel);
    period->setObjectName("energyPeriod");
    period->setToolTip(tr("Set the duration of one clock cycle in picoseconds. The inputs use the same period."));
    period->setRange(2.0, 100.0);
    period->setDecimals(2);
    period->setSuffix(tr(" ps"));
    field(1, tr("Clock period"), period);

    cycles = new QSpinBox(panel);
    cycles->setObjectName("energyCycles");
    cycles->setToolTip(tr("Set the number of cycles to simulate, including the startup cycle."));
    cycles->setRange(3, 128);
    field(2, tr("Clock cycles"), cycles);

    temperature = new QDoubleSpinBox(panel);
    temperature->setObjectName("energyTemperature");
    temperature->setToolTip(tr("Set the operating temperature in kelvin."));
    temperature->setDecimals(2);
    temperature->setRange(0.01, 1000.0);
    temperature->setSingleStep(0.1);
    temperature->setSuffix(QStringLiteral(" K"));
    field(3, tr("Temperature"), temperature);

    relaxation = new QDoubleSpinBox(panel);
    relaxation->setObjectName("energyRelaxation");
    relaxation->setToolTip(tr("Set the cell relaxation time in femtoseconds."));
    relaxation->setDecimals(2);
    relaxation->setRange(0.25, 1000.0);
    relaxation->setSingleStep(0.25);
    relaxation->setSuffix(QStringLiteral(" fs"));
    field(4, tr("Relaxation time"), relaxation);

    const auto apply = [this](const EnergySettings &options) {
        mode->setCurrentIndex(mode->findData(int(options.mode)));
        period->setValue(options.clockPeriodPs);
        cycles->setValue(options.cycles);
        temperature->setValue(options.temperatureK);
        relaxation->setValue(options.relaxationFs);
    };
    apply(initial);
    auto *restore = new QPushButton(tr("Restore Defaults"), panel);
    restore->setObjectName("energyRestoreDefaults");
    restore->setAutoDefault(false);
    field(5, {}, restore);
    connect(restore, &QPushButton::clicked, this, [apply] { apply(EnergySettings{}); });
    body->addLayout(fields);
    auto *periodHint = new QLabel(tr("The input period matches the clock period."), panel);
    periodHint->setWordWrap(true);
    body->addWidget(periodHint);

    auto *preview = new QWidget(panel);
    preview->setObjectName("previewPanel");
    auto *values = new QGridLayout(preview);
    values->setContentsMargins(px(14), px(12), px(14), px(12));
    const auto metric = [&](int column, const QString &title, const QString &objectName) {
        auto *value = new QLabel(preview);
        value->setObjectName(objectName);
        value->setProperty("metric", true);
        values->addWidget(new QLabel(title, preview), 0, column);
        values->addWidget(value, 1, column);
        values->setColumnStretch(column, 1);
        return value;
    };
    auto *step = metric(0, tr("Time step"), "energyStepPreview");
    auto *window = metric(1, tr("Time window"), "energyWindowPreview");
    auto *samples = metric(2, tr("Samples"), "energySamplesPreview");
    body->addWidget(preview);
    auto *hint = new QLabel(panel);
    hint->setWordWrap(true);
    hint->setMinimumHeight(hint->fontMetrics().lineSpacing() * 2);
    body->addWidget(hint);

    const auto refresh = [this, cellCount, step, window, samples, hint] {
        const auto options = settings();
        const auto run = previewEnergyRun(options, cellCount);
        step->setText(tr("%1 fs").arg(locale().toString(run.timeStep * 1e15, 'g', 5)));
        window->setText(tr("%1 ps").arg(locale().toString(run.duration * 1e12, 'g', 7)));
        samples->setText(locale().toString(qulonglong(run.sampleCount)));
        const QString automatic = options.mode == Mode::Automatic
            ? tr("Automatic selects %1. ").arg(mode->itemText(mode->findData(int(run.mode))))
            : QString();
        if (run.mode == Mode::Fast)
            hint->setText(automatic + tr("Use this mode for a rough preview only. Verify results at a smaller time step."));
        else if (run.mode == Mode::Balanced)
            hint->setText(automatic + tr("This mode reduces runtime by using a larger time step."));
        else
            hint->setText(automatic + tr("This mode uses the smallest time step and takes the longest."));
    };
    connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, refresh);
    connect(period, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, refresh);
    connect(cycles, QOverload<int>::of(&QSpinBox::valueChanged), this, refresh);
    connect(temperature, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, refresh);
    connect(relaxation, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, refresh);
    refresh();

    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(panel);
    outer->addWidget(scroll, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    auto *run = buttons->addButton(tr("Run Energy Analysis"), QDialogButtonBox::AcceptRole);
    run->setObjectName("runEnergy");
    run->setToolTip(tr("Estimate energy per cycle and average power for the current layout."));
    run->setDefault(true);
    run->setMinimumWidth(px(126));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(buttons);
    resize(preferred.width(), qMin(sizeHint().height(), preferred.height()));
}

EnergySettings EnergySettingsDialog::settings() const
{
    EnergySettings options;
    options.mode = static_cast<EnergySettings::Mode>(mode->currentData().toInt());
    options.clockPeriodPs = period->value();
    options.cycles = cycles->value();
    options.temperatureK = temperature->value();
    options.relaxationFs = relaxation->value();
    return options;
}

void EnergySettingsDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    const int limit = qBound(75, event->size().width() * 100 / 556, 150);
    fitControls(qMin(UiScale::percent(), limit));
}

void EnergySettingsDialog::fitControls(int scale)
{
    if (controlScale == scale) return;
    controlScale = scale;
    setFont(UiScale::uiFont(scale));
    setStyleSheet(UiScale::style(QStringLiteral(
        "QLabel, QComboBox, QAbstractSpinBox, QLineEdit, QPushButton { font-size: @uiFont; }"
        "QDialog#energySettingsDialog { background: #f5f8fc; }"
        "QWidget#settingsPanel { background: #ffffff; border: 1px solid #dbe3ed; border-radius: 9px; }"
        "QWidget#previewPanel { background: #eef5ff; border-radius: 7px; }"
        "QLabel { background: transparent; color: #52647a; }"
        "QLabel#heading { color: #142b49; font-size: 15px; font-weight: 500; }"
        "QLabel[metric=true] { color: #16478e; font-weight: 500; }"
        "QPushButton { min-height: 18px; padding: 3px 9px; }"
        "QPushButton#runEnergy { background: @primary; border-color: @primary; color: white; font-weight: 500; }"
        "QPushButton#runEnergy:hover { background: @primaryHover; }"), scale));
}
