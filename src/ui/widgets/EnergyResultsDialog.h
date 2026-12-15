#pragma once

#include <QDialog>
#include <QTemporaryDir>

struct EnergyReport;

class EnergyResultsDialog : public QDialog {
    Q_OBJECT
public:
    explicit EnergyResultsDialog(const EnergyReport &report, QWidget *parent = nullptr);
private:
    QTemporaryDir snapshots;
};
