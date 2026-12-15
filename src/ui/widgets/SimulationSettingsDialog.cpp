#include "SimulationSettingsDialog.h"
#include "simulation/SimulationManager.h"
#include "ui/UiScale.h"

#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QResizeEvent>
#include <QSpinBox>
#include <QVBoxLayout>

SimulationSettingsDialog::SimulationSettingsDialog(const SimulationSettings &initial, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Simulation Settings"));
    setObjectName("simulationSettingsDialog");
    const auto preferred = UiScale::windowSize(this, {488, 378});
    const int scale = UiScale::workspacePercent(parent ? parent->window()->size() : preferred);
    const auto px = [scale](int value) { return UiScale::px(value, scale); };
    fitControls(scale);

    auto *outer = new QVBoxLayout(this);
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *body = new QWidget;
    auto *fields = new QGridLayout(body);
    fields->setContentsMargins(px(9), px(5), px(9), px(5));
    fields->setHorizontalSpacing(px(16));
    fields->setVerticalSpacing(px(7));
    fields->setColumnStretch(0, 1);
    const auto section = [&](int row, const QString &text) {
        auto *title = new QLabel(text);
        title->setProperty("heading", true);
        fields->addWidget(title, row, 0, 1, 2);
    };
    const auto field = [&](int row, const char *name, const QString &text, QAbstractSpinBox *box,
                           const QString &tip) {
        box->setObjectName(name);
        box->setMinimumWidth(134);
        box->setToolTip(tip);
        auto *label = new QLabel(text);
        label->setBuddy(box);
        label->setToolTip(tip);
        fields->addWidget(label, row, 0);
        fields->addWidget(box, row, 1);
    };

    section(0, tr("Bistable"));
    samples = new QSpinBox;
    samples->setRange(1, 1000000);
    field(1, "bistableSamples", tr("Samples"), samples,
          tr("Total samples across the run. Use at least one sample per input vector."));
    iterations = new QSpinBox;
    iterations->setRange(1, 100000);
    field(2, "bistableIterations", tr("Max iterations per sample"), iterations,
          tr("Stop after this many updates even if the sample has not converged."));
    tolerance = new QDoubleSpinBox;
    tolerance->setDecimals(8);
    tolerance->setRange(1e-8, 0.1);
    tolerance->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
    field(3, "bistableTolerance", tr("Convergence tolerance"), tolerance,
          tr("Stop when the change in polarization is below this threshold."));

    fields->setRowMinimumHeight(4, px(5));
    section(5, tr("Coherence"));
    temperature = new QDoubleSpinBox;
    temperature->setRange(0.01, 1000);
    temperature->setSuffix(" K");
    field(6, "coherenceTemperature", tr("Temperature"), temperature,
          tr("Set the operating temperature in kelvin."));
    relaxation = new QDoubleSpinBox;
    relaxation->setRange(0.25, 1000);
    relaxation->setSingleStep(0.1);
    relaxation->setSuffix(" fs");
    field(7, "coherenceRelaxation", tr("Relaxation time"), relaxation,
          tr("Set the cell relaxation time in femtoseconds."));
    setValues(initial);
    auto *note = new QLabel(tr("Applies to this design tab, including accelerated and input vector runs. Energy analysis has its own settings."));
    note->setObjectName("scope");
    note->setWordWrap(true);
    fields->addWidget(note, 8, 0, 1, 2);
    fields->setRowStretch(9, 1);
    scroll->setWidget(body);
    outer->addWidget(scroll, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *reset = buttons->addButton(tr("Restore Defaults"), QDialogButtonBox::ResetRole);
    reset->setObjectName("simulationRestoreDefaults");
    buttons->button(QDialogButtonBox::Ok)->setObjectName("applySettings");
    connect(reset, &QPushButton::clicked, this, [this] { setValues({}); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(buttons);
    resize(preferred);
}

void SimulationSettingsDialog::setValues(const SimulationSettings &values)
{
    samples->setValue(values.samples);
    iterations->setValue(values.maxIterations);
    tolerance->setValue(values.tolerance);
    temperature->setValue(values.temperatureK);
    relaxation->setValue(values.relaxationFs);
}

SimulationSettings SimulationSettingsDialog::settings() const
{
    SimulationSettings values;
    values.samples = samples->value();
    values.maxIterations = iterations->value();
    values.tolerance = tolerance->value();
    values.temperatureK = temperature->value();
    values.relaxationFs = relaxation->value();
    return values;
}

void SimulationSettingsDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    const int limit = qBound(75, event->size().width() * 100 / 488, 150);
    fitControls(qMin(UiScale::percent(), limit));
}

void SimulationSettingsDialog::fitControls(int scale)
{
    if (controlScale == scale) return;
    controlScale = scale;
    setFont(UiScale::uiFont(scale));
    setStyleSheet(UiScale::style(
        "QWidget { font-size: @uiFont; }"
        "QLabel[heading=true] { color: #17498f; font-weight: 600; }"
        "QLabel#scope { color: #52647a; }"
        "QAbstractSpinBox { min-height: 23px; padding-left: 6px; }"
        "QPushButton { padding: 4px 12px; }"
        "QPushButton#applySettings { background: @primary; color: white; border-color: @primary; }"
        "QPushButton#applySettings:hover { background: @primaryHover; }", scale));
}
