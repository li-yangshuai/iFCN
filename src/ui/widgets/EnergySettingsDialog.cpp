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
    setFont(UiScale::uiFont(scale));
    setStyleSheet(UiScale::style(QStringLiteral(
        "QWidget { font-size: 15px; }"
        "QDialog#energySettingsDialog { background: #f5f8fc; }"
        "QWidget#settingsPanel { background: #ffffff; border: 1px solid #dbe3ed; border-radius: 9px; }"
        "QWidget#previewPanel { background: #eef5ff; border-radius: 7px; }"
        "QLabel { background: transparent; color: #52647a; }"
        "QLabel#heading { color: #142b49; font-size: 20px; font-weight: 600; }"
        "QLabel[metric=true] { color: #16478e; font-size: 16px; font-weight: 600; }"
        "QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { width: 22px; border: 0; border-left: 1px solid #d8dee8; }"
        "QDoubleSpinBox::up-arrow { image: url(:/chevron-up.svg); width: 10px; height: 7px; }"
        "QDoubleSpinBox::down-arrow { image: url(:/chevron-down.svg); width: 10px; height: 7px; }"
        "QPushButton { min-height: 18px; padding: 3px 9px; }"
        "QPushButton#runEnergy { background: @primary; border-color: @primary; color: white; font-weight: 600; }"
        "QPushButton#runEnergy:hover { background: @primaryHover; }"), scale));

    auto *outer = new QVBoxLayout(this);
    const int margin = px(compact ? 10 : 18);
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
    fields->setHorizontalSpacing(px(14));
    const auto field = [&](int column, const QString &title, QWidget *input) {
        auto *label = new QLabel(title, panel);
        label->setBuddy(input);
        fields->addWidget(label, 0, column);
        fields->addWidget(input, 1, column);
        fields->setColumnStretch(column, 1);
    };
    mode = new QComboBox(panel);
    mode->setObjectName("energyMode");
    mode->setToolTip(tr("Choose how finely to sample each clock cycle. Smaller time steps take longer."));
    mode->addItem(tr("Automatic"), int(Mode::Automatic));
    mode->addItem(tr("Accurate"), int(Mode::Accurate));
    mode->addItem(tr("Balanced"), int(Mode::Balanced));
    mode->addItem(tr("Fast"), int(Mode::Fast));
    mode->setCurrentIndex(mode->findData(int(initial.mode)));
    field(0, tr("Solver mode"), mode);

    period = new QDoubleSpinBox(panel);
    period->setObjectName("energyPeriod");
    period->setToolTip(tr("Set the duration of one clock cycle in picoseconds. The inputs use the same period."));
    period->setRange(2.0, 100.0);
    period->setDecimals(2);
    period->setSuffix(tr(" ps"));
    period->setValue(initial.clockPeriodPs);
    field(1, tr("Clock period"), period);

    cycles = new QSpinBox(panel);
    cycles->setObjectName("energyCycles");
    cycles->setToolTip(tr("Set the number of cycles to simulate, including the startup cycle."));
    cycles->setRange(3, 128);
    cycles->setValue(initial.cycles);
    field(2, tr("Clock cycles"), cycles);
    body->addLayout(fields);
    body->addWidget(new QLabel(tr("The input period matches the clock period."), panel));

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
    return options;
}
