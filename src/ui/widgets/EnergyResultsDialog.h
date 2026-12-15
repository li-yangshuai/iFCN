#pragma once

#include <QDialog>
#include <QTemporaryDir>

struct EnergyReport;

class EnergyResultsDialog : public QDialog {
    Q_OBJECT
public:
    explicit EnergyResultsDialog(const EnergyReport &report, QWidget *parent = nullptr);
signals:
    void waveformRequested(const QString &file);
private:
    QTemporaryDir snapshots;
};
