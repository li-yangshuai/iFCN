#pragma once

#include "power/EnergyRun.h"
#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QSpinBox;

class EnergySettingsDialog : public QDialog
{
    Q_OBJECT
public:
    EnergySettingsDialog(const QString &sourceFile, int cellCount,
                         const EnergySettings &initial, QWidget *parent = nullptr);
    EnergySettings settings() const;

private:
    void resizeEvent(QResizeEvent *event) override;
    void fitControls(int scale);
    int controlScale = 0;
    QComboBox *mode;
    QDoubleSpinBox *period;
    QSpinBox *cycles;
    QDoubleSpinBox *temperature;
    QDoubleSpinBox *relaxation;
};
