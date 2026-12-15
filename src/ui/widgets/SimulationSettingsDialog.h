#pragma once

#include <QDialog>

class QSpinBox;
class QDoubleSpinBox;
struct SimulationSettings;

class SimulationSettingsDialog final : public QDialog
{
public:
    explicit SimulationSettingsDialog(const SimulationSettings &initial, QWidget *parent);
    SimulationSettings settings() const;

private:
    void resizeEvent(QResizeEvent *event) override;
    void fitControls(int scale);
    int controlScale = 0;
    void setValues(const SimulationSettings &values);
    QSpinBox *samples;
    QSpinBox *iterations;
    QDoubleSpinBox *tolerance;
    QDoubleSpinBox *temperature;
    QDoubleSpinBox *relaxation;
};
