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
    QComboBox *mode;
    QDoubleSpinBox *period;
    QSpinBox *cycles;
};
